#include "native_publication.h"
#include "authored_reuse.h"
#include "native_inspection_packet.h"
#include "native_timing.h"
#include "paragraph_optimizer.h"
#include "preview_policy.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result r_ = (x); \
        if (r_ != LITRYN_OK) \
        { \
            return r_; \
        } \
    } while (0)

typedef struct litryn_story_result litryn_story_result;

typedef struct publication_child
{
    litryn_native_presentation native;         /* Owned; empty while this child is retained. */
    litryn_story_result *shared;               /* Reference held on what it captured or reuses. */
    const litryn_native_presentation *current; /* What the scene reads. */
    bool retained;                             /* Bound to an earlier revision: no authority. */
    litryn_authored_origin declaration;        /* Its declaration's place in this revision. */
    litryn_i64 shift;                          /* Bytes its source moved by since then. */
    const char *id;                            /* Its story's, held in the publication's names. */
} publication_child;

struct litryn_native_publication
{
    litryn_allocator caller, allocator;
    size_t live, peak, cap;
    bool limited;
    litryn_vector children, source, html;
    /* With html: litryn_section_piece the output refers to outside it; in sections, the
     * litryn_section_unit * each holds a reference on; in a complete output, the buffers
     * (litryn_vector) they stand in: the svg, the packet and the writer's filled ones. */
    litryn_vector pieces, piece_units, held;
    litryn_document_semantics *semantics;
    litryn_native_scene *scene;
    /* What a retained story needs to become current, but its graph: none outlives its prepare. */
    litryn_native_publication_request request;
    /* One per story, in storage sized to them (DEVELOPMENT "No artificial limits"): the request's
     * plan stores, and the presentation and retention of each child the scene is assembled from. */
    litryn_vector request_reuse, owners, retained;
    litryn_publication_retention *retention;
    litryn_publication_reuse reuse;
    bool flat_snapshot;
    bool glyph_runs;
    bool one_buffer; /* The complete output's same-build control: no pieces. */
    /* Sections only: per directory entry, 1 + the ordinal among the previous sections
     * publication's units of the same kind whose bytes it is (retained paint, definitions, packet
     * or snapshot unit), else 0; and the generations it is relative to and is. */
    litryn_vector unit_reuse;
    litryn_u64 reuse_base, generation;
    /* Where the text owners' headings were set (litryn_semantic_placement), built once they are
     * composed and before the repeated text whose running heads read it. */
    litryn_vector placed;
    litryn_semantic_placements placements;
    /* The names its report's issues and its children hold, for as long as it lives. */
    litryn_held_text names;
    /* Page references (LANGUAGE §12): the table this publication composed with, owned so a
     * story recomposed later reads the same values, and every value its stories read (each with
     * its reference's origin in this revision), which the compile compares with where the targets
     * were set. story_reads is one story's evaluation's scratch. */
    litryn_vector page_table, page_reads, story_reads;
    litryn_semantic_pages pages;
    /* Each page field in a text owner's own text (page_field), with the line it was set on. */
    litryn_vector fields;
    /* The keys its table, its reads and its fields hold. */
    litryn_held_text page_names;
    /* The stop each story is asked for (PUBLISHING "Pending pages"): the request's exact_pages,
     * raised to the furthest stop of a story captured before, which its exact sources may raise. */
    size_t stop;
};

/* A `\\page-number` in a text owner's own text: its read's key and the local display line its
 * value was set on, whose frame gives its page (LANGUAGE §12). */
typedef struct page_field
{
    size_t story, line;
    const char *key; /* Held in the page names of the publication or result holding it. */
} page_field;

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
    /* Every packet unit after the bindings and components, in order: per page its head unit,
     * then its line units (OUTPUT, publication packet). Page i's are packets[packet_first[i]]
     * to packets[packet_first[i + 1]] (NULL where none is held); packet_first has pages + 1. */
    litryn_section_unit **packets;
    size_t *packet_first;
    size_t packet_count;
    /* The outline definitions element and the glyph key it was drawn for (text_svg.h), apart
     * from pages: a keystroke rarely adds a glyph, and drawing every outline again cost more
     * than the page it changed. Empty after any failure. */
    litryn_vector definitions, glyphs;
    size_t definition_segments, definition_empty;
    int64_t definition_provider;
    bool reused_definitions;
    /* Counts sections serializations: each publication's unit reuse is relative to the one
     * before it, which is what these retained pages hold, and whether that one's first paint
     * unit was the outline definitions element. */
    litryn_u64 generation;
    bool had_definitions;
    /* That publication's file picture definitions, its paint units after the outline definitions:
     * how many, and their digests of 32 bytes each in unit order, or none if they were not kept. */
    size_t image_count;
    litryn_vector image_digests;
    /* The pictures that publication defined, each its record (litryn_text_svg_image) and its
     * owner (litryn_raster_image *, held once each): a later publication with a pending page
     * defines the ones it no longer places, since that page's kept paint may place them. */
    litryn_vector images, image_owners;
    size_t html_length; /* The last publication's, the next one's expected size. */
    /* That publication's snapshot units (directory kind 3), each held in directory order (NULL
     * where none is), so the next one states which of its own units are those bytes. */
    litryn_section_unit **snapshot_units;
    size_t snapshot_count;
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

static litryn_u64 le64_field(const unsigned char *p)
{
    litryn_u64 value = 0;
    for (size_t k = 8; k; --k)
    {
        value = (value << 8) | p[k - 1];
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
    litryn_vector_destroy(&r->definitions);
    litryn_vector_destroy(&r->glyphs);
    retention_images_release(r);
    retention_stories_destroy(r);
    litryn_vector_destroy(&r->owners);
    litryn_vector_destroy(&r->owner_ends);
    litryn_vector_destroy(&r->locals);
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

static litryn_result vector_copy(litryn_vector *to, const litryn_vector *from, litryn_allocator a)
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
    return !from->element_size || vector_copy(to, from, a) == LITRYN_OK;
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
    ok = ok && held_copy(r->allocator, &r->owners, &c->owners) &&
         held_copy(r->allocator, &r->owner_ends, &c->owner_ends) &&
         held_copy(r->allocator, &r->locals, &c->locals) &&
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

static void snapshot_state_release(litryn_publication_retention *r)
{
    units_release(r->allocator, r->snapshot_units, r->snapshot_count);
    r->snapshot_units = NULL;
    r->snapshot_count = 0;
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
        snapshot_state_release(r);
        source_state_release(r);
        litryn_vector_destroy(&r->image_digests);
        litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_publication_retention));
    }
}

size_t litryn_publication_retention_painted(const litryn_publication_retention *r,
                                            litryn_u64 resources)
{
    if (!r || r->resources != resources || !r->definitions.length || !r->paints || !r->keys)
    {
        return 0;
    }
    for (size_t p = 0; p < r->pages; ++p)
    {
        if (!r->paints[p] || !r->keys[p])
        {
            return 0;
        }
    }
    return r->pages;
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
    if (scene->line_count != inspection->lines || (inspection->lines && !inspection->line_boxes))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_vector_reserve_exact(owners, scene->line_count ? scene->line_count : 1));
    TRY(litryn_vector_reserve_exact(ends, inspection->pages ? inspection->pages : 1));
    size_t line = 0;
    for (size_t p = 0; p < inspection->pages; ++p)
    {
        while (line < scene->line_count && inspection->line_boxes[line].page == p)
        {
            const litryn_u64 owner =
                ((litryn_u64)scene->lines[line].owner.story << 32) | scene->lines[line].paint;
            TRY(litryn_vector_append(owners, &owner, 1));
            ++line;
        }
        TRY(litryn_vector_append(ends, &owners->length, 1));
    }
    return line == scene->line_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* After an update: what this publication's pages were assembled from (retained_story, owners).
 * On failure none is kept, so no page is proved the same from them. */
static void retention_layout(litryn_publication_retention *r, const litryn_vector *children,
                             const litryn_native_scene_view *scene,
                             const litryn_inspection_view *inspection)
{
    retention_stories_destroy(r);
    litryn_vector_destroy(&r->owners);
    litryn_vector_destroy(&r->owner_ends);
    litryn_vector_destroy(&r->locals);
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
        const litryn_u64 local =
            ((litryn_u64)scene->lines[l].owner.story << 32) | scene->lines[l].owner.local;
        s = scene->lines[l].owner.local < UINT32_MAX ? litryn_vector_append(&r->locals, &local, 1)
                                                     : LITRYN_ERROR_LIMIT;
    }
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
    if (s != LITRYN_OK)
    {
        retention_stories_destroy(r);
        litryn_vector_destroy(&r->owners);
        litryn_vector_destroy(&r->owner_ends);
        litryn_vector_destroy(&r->locals);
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
            same[i] &= from[i] == i || !shown.pages[i].line_count;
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

static void retention_update(litryn_publication_retention *r, litryn_u64 resources, size_t pages,
                             litryn_u64 publication, const litryn_vector *keys,
                             const size_t *key_ends, const litryn_vector *frames,
                             const size_t *frames_ends, const size_t *spans,
                             const unsigned char *svg, const bool *referred_pages,
                             litryn_section_unit **made_paint, const unsigned char *html,
                             const litryn_section_piece *pieces, size_t piece_count,
                             litryn_section_unit **fresh, const size_t *kept_from, size_t **first,
                             size_t packet_count, const litryn_publication_retention *records,
                             size_t pending)
{
    /* Units are shared: a unit the output refers to is a kept or freshly made one, and only the
     * others are copied out of the output, each into its own exactly sized unit. */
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
    /* The artifact's directory locates each packet unit: see evaluated_html.c. */
    litryn_u64 lengths[3] = {0};
    for (size_t i = 0; i < 3; ++i)
    {
        for (size_t k = 0; k < 8; ++k)
        {
            lengths[i] = (lengths[i] << 8) | html[8 + i * 8 + k];
        }
    }
    /* Logical offsets: the buffer's own discount the pieces before them. */
    size_t logical = 48 + (size_t)lengths[0] + (size_t)lengths[1];
    size_t external = 0;
    size_t piece = 0;
    for (size_t k = 0; k < piece_count; ++k)
    {
        external += pieces[k].length;
    }
    /* Units of kind 2: bindings, components, then pages' heads and lines. The page table (its
     * count, then 16 bytes and 40 a page) and the directory follow every piece. */
    const size_t entries = (size_t)be64_field(html + 40) / 16;
    const unsigned char *table = html + logical + (size_t)lengths[2] - external;
    const unsigned char *directory = table + 16 + 40 * (size_t)be64_field(table);
    /* Paint pieces stand in the body and snapshot chunks in the snapshot, before every packet
     * piece. */
    external = 0;
    while (piece < piece_count && (pieces[piece].kind == 1 || pieces[piece].kind == 3))
    {
        external += pieces[piece++].length;
    }
    size_t units = 0;
    for (size_t i = 0, unit = 0; i < entries; ++i)
    {
        units += directory[i * 16 + 7] == 2 && unit++ >= 2;
    }
    if (units != packet_count)
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t packet_unit = 0;
    for (size_t i = 0; s == LITRYN_OK && i < entries; ++i)
    {
        const unsigned char *entry = directory + i * 16;
        if (entry[7] != 2)
        {
            continue;
        }
        const litryn_u64 length = be64_field(entry + 8);
        /* By unit: an empty unit shares its offset with the next. */
        const bool referred = piece < piece_count && pieces[piece].unit == packet_unit;
        if (referred && (pieces[piece].kind != 2 || pieces[piece].length != length ||
                         pieces[piece].at != logical))
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        if (packet_unit >= 2)
        {
            const size_t k = packet_unit - 2;
            const size_t was = kept_from ? kept_from[k] : 0;
            if (referred && fresh && fresh[k])
            {
                /* Made for this publication from its packet: the retention takes it over. */
                if (litryn_section_unit_bytes(fresh[k]) != pieces[piece].bytes)
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                    break;
                }
                next[0][k] = fresh[k];
                fresh[k] = NULL;
            }
            else if (referred)
            {
                /* A unit this retention held, kept. */
                if (!was || was > kept_count || !kept_packets[was - 1] ||
                    litryn_section_unit_bytes(kept_packets[was - 1]) != pieces[piece].bytes)
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                    break;
                }
                next[0][k] = kept_packets[was - 1];
                ++next[0][k]->references;
            }
            else
            {
                s = litryn_section_unit_create(r->allocator, html + logical - external,
                                               (size_t)length, &next[0][k]);
            }
        }
        if (referred)
        {
            external += (size_t)length;
            ++piece;
        }
        logical += (size_t)length;
        ++packet_unit;
    }
    if (s == LITRYN_OK && piece != piece_count)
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
        const bool elsewhere = apart && page < pending;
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
        if (referred_pages && referred_pages[page])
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

static void *allocate(void *user, size_t size, size_t alignment)
{
    litryn_native_publication *p = user;
    if (size > p->cap - p->live)
    {
        p->limited = true;
        return NULL;
    }
    void *memory = NULL;
    if (litryn_allocate(p->caller, size, alignment, &memory) != LITRYN_OK)
    {
        return NULL;
    }
    p->live += size;
    if (p->live > p->peak)
    {
        p->peak = p->live;
    }
    return memory;
}

static void release(void *user, void *memory, size_t size, size_t alignment)
{
    litryn_native_publication *p = user;
    if (memory)
    {
        p->live -= size;
        litryn_deallocate(p->caller, memory, size, alignment);
    }
}

static void story_result_release(litryn_story_result *);

static void pieces_release(litryn_vector *pieces, litryn_vector *units, litryn_vector *held);

void litryn_native_publication_destroy(litryn_native_publication *p)
{
    if (!p)
    {
        return;
    }
    litryn_native_scene_destroy(p->scene);
    litryn_document_semantics_release(p->semantics);
    publication_child *children = p->children.data;
    for (size_t i = 0; i < p->children.length; ++i)
    {
        litryn_native_presentation_destroy(&children[i].native);
        story_result_release(children[i].shared);
    }
    litryn_vector_destroy(&p->children);
    litryn_vector_destroy(&p->source);
    litryn_vector_destroy(&p->html);
    pieces_release(&p->pieces, &p->piece_units, &p->held);
    litryn_vector_destroy(&p->unit_reuse);
    litryn_vector_destroy(&p->request_reuse);
    litryn_vector_destroy(&p->owners);
    litryn_vector_destroy(&p->retained);
    litryn_vector_destroy(&p->placed);
    litryn_vector_destroy(&p->page_table);
    litryn_vector_destroy(&p->page_reads);
    litryn_vector_destroy(&p->story_reads);
    litryn_held_text_destroy(&p->names);
    litryn_vector_destroy(&p->fields);
    litryn_held_text_destroy(&p->page_names);
    litryn_deallocate(p->caller, p, sizeof(*p), _Alignof(litryn_native_publication));
}

static void pieces_release(litryn_vector *pieces, litryn_vector *units, litryn_vector *held)
{
    litryn_section_unit **kept = units->data;
    for (size_t i = 0; i < units->length; ++i)
    {
        litryn_section_unit_drop(kept[i]);
    }
    litryn_vector *buffers = held->data;
    for (size_t i = 0; i < held->length; ++i)
    {
        litryn_vector_destroy(&buffers[i]);
    }
    litryn_vector_destroy(held);
    litryn_vector_destroy(units);
    litryn_vector_destroy(pieces);
}

static litryn_result debit(size_t *remaining, size_t used)
{
    if (used > *remaining)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *remaining -= used;
    return LITRYN_OK;
}

static litryn_result debit64(litryn_u64 *remaining, litryn_u64 used)
{
    if (used > *remaining)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *remaining -= used;
    return LITRYN_OK;
}

static litryn_result flow_debit(litryn_content_realize_limits *l, const litryn_flow_budget *w)
{
    TRY(debit(&l->visits, w->visits));
    TRY(debit(&l->inspected_bytes, w->bytes));
    TRY(debit(&l->records, w->records));
    TRY(debit(&l->logical_bytes, w->logical));
    TRY(debit(&l->persistent_empty, w->persistent_empty));
    return LITRYN_OK;
}

static bool document_available(const litryn_document_limits *l)
{
    return l->calls && l->storage_bytes && l->payload_bytes && l->table_entries &&
           l->instructions && l->native_operations && l->registry_visits && l->registry_bytes &&
           l->binding_visits && l->binding_bytes && l->graph_nodes && l->graph_edges &&
           l->graph_bytes && l->flow.visits && l->flow.inspected_bytes && l->flow.records &&
           l->flow.logical_bytes && l->flow.persistent_empty && l->flow.depth &&
           l->flow.storage_bytes;
}

static bool document_limited(const litryn_document_report *r)
{
    if (r->outcome == LITRYN_DOCUMENT_LIMIT ||
        ((r->outcome == LITRYN_DOCUMENT_CONTEXT || r->outcome == LITRYN_DOCUMENT_REALIZATION) &&
         r->realization.outcome == LITRYN_CONTENT_REALIZE_LIMIT) ||
        (r->outcome == LITRYN_DOCUMENT_ASSEMBLY && r->assembly.outcome == LITRYN_ASSEMBLY_LIMIT))
    {
        return true;
    }
    if (r->outcome != LITRYN_DOCUMENT_SETUP && r->outcome != LITRYN_DOCUMENT_CALL)
    {
        return false;
    }
    switch (r->runtime.outcome)
    {
        case LITRYN_LUAJIT_PAYLOAD_LIMIT:
        case LITRYN_LUAJIT_VM_LIMIT:
        case LITRYN_LUAJIT_INSTRUCTION_LIMIT:
        case LITRYN_LUAJIT_RESULT_LIMIT:
        case LITRYN_LUAJIT_INPUT_LIMIT:
        case LITRYN_LUAJIT_NATIVE_LIMIT:
            return true;
        default:
            return r->runtime.invocation.outcome == LITRYN_LUAJIT_COMMAND_LIMIT;
    }
}

litryn_result litryn_native_document_refusal(const litryn_document_report *r)
{
    return r->outcome == LITRYN_DOCUMENT_EVALUATED ? LITRYN_OK
           : document_limited(r)                   ? LITRYN_ERROR_LIMIT
                                                   : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result document_debit(litryn_document_limits *l, const litryn_document_report *r,
                                    size_t calls)
{
    const litryn_document_work *w = &r->work;
    TRY(debit(&l->calls, calls));
#define DEBIT(field) TRY(debit(&l->field, w->field))
    DEBIT(payload_bytes);
    DEBIT(table_entries);
    DEBIT(registry_visits);
    DEBIT(registry_bytes);
    DEBIT(binding_visits);
    DEBIT(binding_bytes);
    DEBIT(graph_nodes);
    DEBIT(graph_edges);
    DEBIT(graph_bytes);
#undef DEBIT
    TRY(debit64(&l->instructions, w->instructions));
    TRY(debit64(&l->native_operations, w->native_operations));
    TRY(flow_debit(&l->flow, &w->context.flow));
    TRY(flow_debit(&l->flow, &w->assembly.flow));
    TRY(flow_debit(&l->flow, &w->realization.flow));
    return LITRYN_OK;
}

static bool capture_available(const litryn_native_capture_limits *l,
                              const litryn_evaluated_limits *p)
{
    return p->bytes && p->records && p->visits && p->depth && p->storage_bytes &&
           l->display.pages && l->display.lines && l->display.clusters && l->display.glyphs &&
           l->display.mappings && l->display.bytes && l->outlines.unique_glyphs &&
           l->outlines.segments && l->outlines.provider_work > 0 && l->targets.targets &&
           l->targets.mappings && l->targets.visits && l->targets.blank_targets &&
           l->targets.gap_targets && l->gaps.gaps && l->gaps.visits && l->inspection.records &&
           l->inspection.query_visits && l->edit.stops && l->edit.construction_visits &&
           l->edit.targets && l->edit.records && l->edit.blank_cells && l->edit.gap_cells &&
           l->edit.singleton_stops;
}

static size_t maximum(size_t a, size_t b)
{
    return a > b ? a : b;
}

/* What capture read from its evaluated input, kept so a retained story debits exactly as cold. */
typedef struct capture_input
{
    size_t paragraphs, items, mappings, bytes;
} capture_input;

static litryn_result capture_debit(litryn_native_capture_limits *l, litryn_evaluated_limits *q,
                                   const capture_input *input, const litryn_native_presentation *p,
                                   const litryn_native_report *r)
{
    litryn_text_display_view d;
    litryn_native_edit_view edit;
    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &d));
    TRY(litryn_native_edit_get(p->interaction.geometry, &edit));
    TRY(debit(&q->bytes, r->projection.bytes));
    TRY(debit(&q->records, r->projection.records));
    TRY(debit(&q->visits, r->projection.visits));
    /* Count admitted input even when it is overset and has no placed paint.
     * Common pages are one publication, not summed once per child. */
    TRY(debit(&l->display.lines, maximum(r->layout.selected_lines, input->paragraphs)));
    TRY(debit(&l->display.clusters, maximum(d.cluster_count, input->items)));
    TRY(debit(&l->display.glyphs, d.draw_count));
    TRY(debit(&l->display.mappings, maximum(d.mapping_count, input->mappings)));
    TRY(debit(&l->display.bytes, maximum(d.display_length, input->bytes)));
    TRY(debit(&l->outlines.unique_glyphs, r->bounds.calls));
    TRY(debit(&l->outlines.segments, r->bounds.segments));
    if (r->bounds.provider_work < 0 || r->bounds.provider_work > l->outlines.provider_work)
    {
        return LITRYN_ERROR_LIMIT;
    }
    l->outlines.provider_work -= r->bounds.provider_work;
    TRY(debit(&l->targets.targets, p->edits.targets.length));
    TRY(debit(&l->targets.mappings, p->edits.mappings.length));
    TRY(debit(&l->targets.visits, p->edits.visits));
    TRY(debit(&l->targets.gap_targets, p->edits.gap_targets));
    const litryn_forward_target *targets = p->edits.targets.data;
    for (size_t i = 0; i < p->edits.targets.length; ++i)
    {
        if (targets[i].kind == LITRYN_FORWARD_TARGET_BLANKLINE ||
            targets[i].kind == LITRYN_FORWARD_TARGET_EMPTY_STORY)
        {
            TRY(debit(&l->targets.blank_targets, 1));
        }
    }
    TRY(debit(&l->gaps.gaps, p->edits.gap_targets));
    TRY(debit(&l->gaps.visits, r->gap_visits));
    TRY(debit(&l->inspection.records, r->inspection.records));
    /* Capture visits are bounded within each capture by its own input-scaled budget; a query's
     * allowance is not a cumulative workload (DEVELOPMENT "No artificial limits"). */
    /* The index constructor's work is bounded by its record reservation; query
     * allowances and per-target planner ceilings are not cumulative workloads. */
    if (edit.count > SIZE_MAX / 2 || edit.lines > SIZE_MAX / 2)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(debit(&l->edit.targets, edit.targets));
    TRY(debit(&l->edit.records, maximum(edit.count, maximum(edit.pages, edit.lines * 2))));
    /* Counted as the index was built, not read again from every cell of every page. */
    TRY(debit(&l->edit.blank_cells, edit.blanks));
    TRY(debit(&l->edit.gap_cells, edit.gaps));
    if (edit.gaps > SIZE_MAX - edit.blanks)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(debit(&l->edit.singleton_stops, edit.blanks + edit.gaps));
    TRY(debit(&l->edit.stops, edit.count * 2));
    TRY(debit(&l->edit.construction_visits, p->interaction.visits));
    return LITRYN_OK;
}

static litryn_result add_size(size_t *total, size_t n)
{
    if (n > SIZE_MAX - *total)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *total += n;
    return LITRYN_OK;
}

static size_t saturating(size_t a, size_t b)
{
    return b > SIZE_MAX - a ? SIZE_MAX : a + b;
}

/* `work` gains the search counters of one composition's `layout`. */
static void search_work_take(litryn_native_search_work *work,
                             const litryn_text_layout_report *layout)
{
    work->optimizer_states = saturating(work->optimizer_states, layout->optimizer_states);
    work->optimizer_edges = saturating(work->optimizer_edges, layout->optimizer_edges);
    work->optimizer_certified = saturating(work->optimizer_certified, layout->optimizer_certified);
    work->optimizer_exact = saturating(work->optimizer_exact, layout->optimizer_exact);
    for (size_t i = 0; i < 22; ++i)
    {
        work->search_details[i] = saturating(work->search_details[i], layout->search_details[i]);
    }
}

void litryn_native_search_work_add(litryn_text_layout_report *layout,
                                   const litryn_native_search_work *work)
{
    layout->optimizer_states = saturating(layout->optimizer_states, work->optimizer_states);
    layout->optimizer_edges = saturating(layout->optimizer_edges, work->optimizer_edges);
    layout->optimizer_certified =
        saturating(layout->optimizer_certified, work->optimizer_certified);
    layout->optimizer_exact = saturating(layout->optimizer_exact, work->optimizer_exact);
    for (size_t i = 0; i < 22; ++i)
    {
        layout->search_details[i] = saturating(layout->search_details[i], work->search_details[i]);
    }
}

static litryn_result report_add(litryn_native_report *total, const litryn_native_report *child)
{
    for (size_t i = 0; i < 10; ++i)
    {
        if (child->cpu_us[i] > UINT64_MAX - total->cpu_us[i])
        {
            return LITRYN_ERROR_LIMIT;
        }
        total->cpu_us[i] += child->cpu_us[i];
    }
    for (size_t i = 0; i < LITRYN_NATIVE_STOP_CAUSES; ++i)
    {
        TRY(add_size(&total->stops_refused[i], child->stops_refused[i]));
    }
    TRY(add_size(&total->bounds.calls, child->bounds.calls));
    TRY(add_size(&total->regions, child->regions));
    TRY(add_size(&total->query_bytes, child->query_bytes));
    TRY(add_size(&total->projection.bytes, child->projection.bytes));
    TRY(add_size(&total->projection.records, child->projection.records));
    TRY(add_size(&total->projection.visits, child->projection.visits));
    litryn_text_layout_report *a = &total->layout;
    const litryn_text_layout_report *b = &child->layout;
#define ADD(field) TRY(add_size(&a->field, b->field))
    ADD(selected_lines);
    ADD(adjusted_spaces);
    ADD(provider_calls);
    ADD(total_shaper_calls);
    ADD(expanded_fragments);
    ADD(tracked_pairs);
    ADD(optical_edges);
    ADD(overfull_lines);
    ADD(automatic_candidates);
    ADD(automatic_breaks);
    ADD(unavailable_language_spans);
    ADD(unpatterned_runs);
    ADD(unloaded_runs);
    ADD(optimizer_states);
    ADD(optimizer_edges);
    ADD(optimizer_certified);
    ADD(optimizer_exact);
    ADD(shaping.work.shaper_calls);
    ADD(reuse_hits);
    ADD(reuse_misses);
    ADD(reuse_key_bytes);
    ADD(reuse_compare_bytes);
    ADD(reuse_probes);
    ADD(reuse_partner_hits);
    ADD(reuse_restacked);
    ADD(placed_lines);
#undef ADD
    for (size_t i = 0; i < 22; ++i)
    {
        TRY(add_size(&a->search_details[i], b->search_details[i]));
    }
    for (size_t i = 0;
         i < b->line_usage_count && a->line_usage_count < LITRYN_COMPOSITION_DIAGNOSTIC_LINES; ++i)
    {
        a->line_usage[a->line_usage_count++] = b->line_usage[i];
    }
    for (size_t i = 0; i < b->unpatterned_origin_count &&
                       a->unpatterned_origin_count < LITRYN_COMPOSITION_DIAGNOSTIC_LINES;
         ++i)
    {
        a->unpatterned_origins[a->unpatterned_origin_count++] = b->unpatterned_origins[i];
    }
    for (size_t i = 0; i < b->unloaded_origin_count &&
                       a->unloaded_origin_count < LITRYN_COMPOSITION_DIAGNOSTIC_LINES;
         ++i)
    {
        a->unloaded_origins[a->unloaded_origin_count++] = b->unloaded_origins[i];
    }
    TRY(add_size(&a->undivided_runs, b->undivided_runs));
    for (size_t i = 0; i < b->undivided_origin_count; ++i)
    {
        bool known = false;
        for (size_t k = 0; k < a->undivided_origin_count; ++k)
        {
            known = known || a->undivided_packs[k] == b->undivided_packs[i];
        }
        if (!known && a->undivided_origin_count < 4)
        {
            a->undivided_packs[a->undivided_origin_count] = b->undivided_packs[i];
            a->undivided_origins[a->undivided_origin_count++] = b->undivided_origins[i];
        }
    }
    TRY(add_size(&a->regional_runs, b->regional_runs));
    for (size_t i = 0; i < b->regional_origin_count &&
                       a->regional_origin_count < LITRYN_COMPOSITION_DIAGNOSTIC_LINES;
         ++i)
    {
        a->regional_origins[a->regional_origin_count++] = b->regional_origins[i];
    }
    TRY(add_size(&a->tolerance_paragraphs, b->tolerance_paragraphs));
    for (size_t i = 0; i < b->tolerance_origin_count &&
                       a->tolerance_origin_count < LITRYN_COMPOSITION_DIAGNOSTIC_LINES;
         ++i)
    {
        a->tolerance_origins[a->tolerance_origin_count++] = b->tolerance_origins[i];
    }
    if (b->total_overflow > UINT64_MAX - a->total_overflow)
    {
        return LITRYN_ERROR_LIMIT;
    }
    a->total_overflow += b->total_overflow;
    a->optimized |= b->optimized;
    a->configured |= b->configured;
    a->justified |= b->justified;
    a->overset |= b->overset;
    a->phase = b->phase;
    total->phase = child->phase;
    return LITRYN_OK;
}

/* Story results.
 *
 * A story result is what one story's evaluation and capture produced: display, inspection and edit
 * geometry, retained between publications when every input it depends on is byte-equal. The key
 * below is those inputs, compared exactly, never hashed: the story's own declaration; its frames
 * and their geometry; the semantic numbers and labels it reads; and, for the whole store, every
 * root declaration other than stories, pages and flows, plus pages, resources, fonts, the
 * hyphenation packs' generation and evaluation trust. A story that called an extension is never
 * retained, because nothing states what its result reads.
 *
 * Handles and source offsets inside a result are those of its capture, and handles do not survive
 * an authored update, so a retained result grants nothing. Paint, hit testing and the reader's
 * packet use its geometry, which holds only logical positions. Anything needing authority makes the
 * story current first (litryn_native_publication_story_current), from the current source. */
struct litryn_story_result
{
    litryn_story_store *store;
    size_t references;
    litryn_native_publication *charged; /* The publication whose budget its capture charges. */
    size_t bytes, peak;                 /* Live and highest live during capture. */
    litryn_native_presentation native;
    litryn_document_report document;
    litryn_native_report report;
    capture_input input;
    size_t start; /* Its declaration's source start at capture. */
    char *id;     /* Its story's, in id_bytes allocated bytes, once a store keeps it. */
    size_t id_bytes;
    litryn_vector key;
    /* Its itemization's keepable paragraphs, for the story's next evaluation of the same authored
     * lineage (litryn_text_reuse). */
    litryn_text_chunk_set *chunks;
    litryn_u64 lineage;
    /* The page values its text read (litryn_semantic_page, origins at capture): it is kept for a
     * table only where each still reads the same. Its page fields' lines (page_field). */
    litryn_vector reads, fields;
    /* Its calls to no command and its problems standing in (litryn_semantic_issue, origins at
     * capture), and its problem count: listed again wherever it is retained. */
    litryn_vector unknown;
    size_t problems;
    litryn_held_text page_names; /* Their keys, and the calls' names. */
    /* While its presentation holds a layout continuation: the result whose presentation was its
     * capture's previous one, which the continuation's display reads (a reference). */
    litryn_story_result *continued_from;
};

struct litryn_story_store
{
    litryn_allocator allocator;
    size_t retained_bytes, limit;
    litryn_vector shared;
    litryn_vector pages; /* The number of stories and the pages' count and sizes. */

    litryn_vector entries; /* story_entry, one per retained story (DEVELOPMENT "No artificial
                              limits": no table). */
};

/* A story's last result, or (assumed) its last composed while page values were still the first
 * pass's assumption (LANGUAGE §12): an edit elsewhere then finds a result for each pass. */
typedef struct story_entry
{
    litryn_story_result *result; /* Its story's id is result->id; NULL while the entry is free. */
    /* With a stopped result (PUBLISHING "Pending pages"): the story's last whole one, which a
     * capture of more pages than the result holds takes its pages and lines from, as the stopped
     * one has none past its stop. */
    litryn_story_result *whole;
    /* A stopped result whose capture's layout continuation (litryn_native_presentation
     * .continuation) the story's captures of the same inputs past its stop continue: the result
     * itself or one before it, counted in the store's retained bytes once. `held`: made or taken
     * by the publication under way; one that is neither drops it when it ends. */
    litryn_story_result *continued;
    size_t continued_bytes; /* What it adds to the store's retained bytes, its previous's too. */
    bool assumed, held;
} story_entry;

static void *story_allocate(void *user, size_t size, size_t alignment)
{
    litryn_story_result *r = user;
    litryn_native_publication *p = r->charged;
    if (p && size > p->cap - p->live)
    {
        p->limited = true;
        return NULL;
    }
    void *memory = NULL;
    if (litryn_allocate(r->store->allocator, size, alignment, &memory) != LITRYN_OK)
    {
        return NULL;
    }
    r->bytes += size;
    r->peak = r->bytes > r->peak ? r->bytes : r->peak;
    if (p)
    {
        p->live += size;
        p->peak = p->live > p->peak ? p->live : p->peak;
    }
    return memory;
}

static void story_release(void *user, void *memory, size_t size, size_t alignment)
{
    litryn_story_result *r = user;
    if (memory)
    {
        litryn_deallocate(r->store->allocator, memory, size, alignment);
        r->bytes -= size;
        if (r->charged)
        {
            r->charged->live -= size;
        }
    }
}

/* The statement and view a story's evaluation may take its last one from: its retained result of
 * this lineage, evaluated at the statement's revision (litryn_document_local_edit). */
static void take_local(litryn_document_request *request, const litryn_native_publication_request *q,
                       const litryn_story_result *last)
{
    request->local = (litryn_document_local_edit){0};
    request->last = NULL;
    const litryn_evaluated_view *view =
        last && last->native.frame ? litryn_render_frame_semantics(last->native.frame) : NULL;
    litryn_evaluated_snapshot v;
    if (last && q->local.stated && !q->paragraph_edits_full &&
        last->lineage == q->authored_lineage && view &&
        litryn_evaluated_get(view, &v) == LITRYN_OK && v.identity.revision == q->local.since)
    {
        request->local = q->local;
        request->last = view;
    }
}

static bool same_occurrence(const litryn_content_occurrence *x, const litryn_content_occurrence *y)
{
    return x->owner.domain == y->owner.domain && x->owner.occurrence == y->owner.occurrence &&
           x->owner.construction == y->owner.construction && x->parent == y->parent &&
           x->edge == y->edge && x->invocation == y->invocation && x->forward == y->forward &&
           x->call == y->call && x->has_reference == y->has_reference &&
           x->note_mark == y->note_mark && x->context == y->context &&
           litryn_authored_handle_equal(x->authored, y->authored);
}

/* A realization that took the last one's occurrences and contexts names the same ones a full
 * realization makes: each occurrence's node, place and context, and each context's place, owner
 * and paragraph style. */
static bool same_realized(const litryn_content_realization *x, const litryn_content_realization *y)
{
    const size_t count = litryn_content_realization_occurrence_count(x);
    if (count != litryn_content_realization_occurrence_count(y))
    {
        return false;
    }
    for (size_t i = 0; i < count; ++i)
    {
        litryn_content_occurrence a, b;
        if (litryn_content_realization_occurrence(x, i, &a) != LITRYN_OK ||
            litryn_content_realization_occurrence(y, i, &b) != LITRYN_OK ||
            !same_occurrence(&a, &b))
        {
            return false;
        }
    }
    litryn_text_itemization_view u, v;
    if (litryn_text_itemization_get(litryn_content_realization_items(x), &u) != LITRYN_OK ||
        litryn_text_itemization_get(litryn_content_realization_items(y), &v) != LITRYN_OK)
    {
        return false;
    }
    size_t n = 0, m = 0;
    const litryn_typography_context *c =
        litryn_typography_store_contexts(litryn_typography_store_of(u.typography), &n);
    const litryn_typography_context *d =
        litryn_typography_store_contexts(litryn_typography_store_of(v.typography), &m);
    if (n != m)
    {
        return false;
    }
    for (size_t i = 0; i < n; ++i)
    {
        if (c[i].semantic != d[i].semantic || c[i].parent != d[i].parent ||
            c[i].identity.domain != d[i].identity.domain ||
            c[i].identity.occurrence != d[i].identity.occurrence ||
            !litryn_authored_handle_equal(c[i].owner, d[i].owner) ||
            c[i].paragraph_scope != d[i].paragraph_scope ||
            strcmp(c[i].paragraph_style, d[i].paragraph_style) != 0)
        {
            return false;
        }
    }
    return true;
}

/* A story's evaluation report as the publication report's: its diagnostic held again with the
 * caller's allocator, which outlives the publication's own that held it. */
static litryn_result report_document(litryn_allocator caller, litryn_document_report *into,
                                     const litryn_document_report *from)
{
    litryn_document_report_release(into);
    *into = *from;
    into->result = NULL;
    into->diagnostic = NULL;
    into->runtime.diagnostic_length = 0;
    litryn_held_text_init(&into->text, caller);
    const char *held = "";
    const litryn_result r = from->runtime.diagnostic_length
                                ? litryn_held_text_hold(&into->text, from->diagnostic,
                                                        from->runtime.diagnostic_length, &held)
                                : LITRYN_OK;
    if (r == LITRYN_OK)
    {
        into->diagnostic = (const unsigned char *)held;
        into->runtime.diagnostic_length = from->runtime.diagnostic_length;
    }
    return r;
}

/* The oracle for kept paragraphs and a taken realization: the same story evaluated without them
 * itemizes alike, and without the last realization realizes alike. */
static litryn_result verify_kept(litryn_allocator a, const litryn_document_request *request,
                                 const litryn_document_report *document)
{
    const bool spliced = litryn_document_spliced(document->result);
    if (!request->text.previous && !spliced)
    {
        return LITRYN_OK;
    }
    litryn_document_request cold = *request;
    cold.text.previous = NULL;
    cold.local = (litryn_document_local_edit){0};
    cold.last = NULL;
    /* The same table, but what it reads is the story's evaluation's to record, once. */
    litryn_semantic_pages quiet = {0};
    if (cold.document.pages)
    {
        quiet = *cold.document.pages;
        quiet.reads = NULL;
        cold.document.pages = &quiet;
    }
    litryn_document_report fresh = {0};
    litryn_result r = litryn_document_evaluate(a, &cold, &fresh);
    if (r == LITRYN_OK)
    {
        r = litryn_native_document_refusal(&fresh);
    }
    if (r == LITRYN_OK &&
        !litryn_text_itemization_equal(
            litryn_content_realization_items(litryn_document_realization(document->result)),
            litryn_content_realization_items(litryn_document_realization(fresh.result))))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK && spliced &&
        !same_realized(litryn_document_realization(document->result),
                       litryn_document_realization(fresh.result)))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_document_destroy(fresh.result);
    litryn_document_report_release(&fresh);
    return r;
}

/* A Text's locator token in the authored result the evaluation reads (litryn_text_locate_fn). */
static bool locate_text(void *user, litryn_authored_handle text, litryn_u64 *token)
{
    const litryn_authored_result *authored = user;
    litryn_authored_locator locator;
    if (!authored || !litryn_authored_result_has_locators(authored) ||
        litryn_authored_locator_from_handle(authored, text, &locator) != LITRYN_OK)
    {
        return false;
    }
    *token = locator.token;
    return true;
}

static void story_result_release(litryn_story_result *r)
{
    if (!r || --r->references)
    {
        return;
    }
    r->charged = NULL;
    story_result_release(r->continued_from);
    litryn_native_presentation_destroy(&r->native);
    litryn_vector_destroy(&r->key);
    litryn_vector_destroy(&r->reads);
    litryn_vector_destroy(&r->fields);
    litryn_vector_destroy(&r->unknown);
    litryn_held_text_destroy(&r->page_names);
    litryn_text_chunk_set_destroy(r->chunks);
    litryn_deallocate(r->store->allocator, r->id, r->id_bytes, 1);
    litryn_deallocate(r->store->allocator, r, sizeof(*r), _Alignof(litryn_story_result));
}

/* The entry's continued result, out of it and its bytes no longer counted where they were counted
 * for it alone; the caller holds its reference. */
static litryn_story_result *continued_take(litryn_story_store *store, story_entry *e)
{
    litryn_story_result *c = e->continued;
    e->continued = NULL;
    store->retained_bytes -= e->continued_bytes;
    e->continued_bytes = 0;
    return c;
}

/* Ends r's layout continuation and its hold on the result its previous presentation is; `counted`:
 * r's bytes are in the store's retained bytes, which lose what it frees. */
static void continuation_end(litryn_story_store *store, litryn_story_result *r, bool counted)
{
    if (!r || !r->native.continuation)
    {
        return;
    }
    const size_t bytes = r->bytes;
    litryn_text_layout_continuation_destroy(r->native.continuation);
    r->native.continuation = NULL;
    store->retained_bytes -= counted ? bytes - r->bytes : 0;
    story_result_release(r->continued_from);
    r->continued_from = NULL;
}

/* A continued result's continuation ended and the reference to it released. */
static void continued_release(litryn_story_store *store, litryn_story_result *c, bool counted)
{
    continuation_end(store, c, counted);
    story_result_release(c);
}

static void continued_drop(litryn_story_store *store, story_entry *e)
{
    litryn_story_result *c = continued_take(store, e);
    continued_release(store, c, c == e->result || c == e->whole);
}

static void store_drop(litryn_story_store *store, size_t at)
{
    story_entry *e = (story_entry *)store->entries.data + at;
    continued_drop(store, e);
    litryn_story_result *kept[2] = {e->result, e->whole};
    e->result = NULL;
    e->whole = NULL;
    for (size_t k = 0; k < 2; ++k)
    {
        if (kept[k])
        {
            store->retained_bytes -= kept[k]->bytes;
            story_result_release(kept[k]);
        }
    }
}

static void store_clear(litryn_story_store *store)
{
    for (size_t i = 0; i < store->entries.length; ++i)
    {
        store_drop(store, i);
    }
    store->entries.length = 0;
}

/* A continuation the publication just ended neither made nor took is dropped, whether it ended
 * well or not: it serves only the captures that follow its own at its revision, past its stop. */
static void continuations_settle(litryn_story_store *store)
{
    story_entry *entries = store ? store->entries.data : NULL;
    for (size_t k = 0; store && k < store->entries.length; ++k)
    {
        if (!entries[k].held)
        {
            continued_drop(store, &entries[k]);
        }
        entries[k].held = false;
    }
}

/* What every story's last result was made from is no longer known: none is replayed whole. */
static void store_unkeyed(litryn_story_store *store)
{
    story_entry *entries = store->entries.data;
    for (size_t i = 0; i < store->entries.length; ++i)
    {
        if (entries[i].result)
        {
            entries[i].result->key.length = 0;
        }
        /* A continuation's flow reads the pages its graph had. */
        continued_drop(store, &entries[i]);
    }
}

static bool same_key(const litryn_vector *a, const litryn_vector *b)
{
    return a->length == b->length && (!a->length || !memcmp(a->data, b->data, a->length));
}

static litryn_result key_replace(litryn_vector *to, const litryn_vector *from)
{
    to->length = 0;
    TRY(litryn_vector_reserve(to, from->length));
    return from->length ? litryn_vector_append(to, from->data, from->length) : LITRYN_OK;
}

litryn_result litryn_story_store_create(litryn_allocator a, size_t retained_limit,
                                        litryn_story_store **out)
{
    if (!litryn_allocator_is_valid(a) || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_story_store *store = NULL;
    TRY(litryn_allocate(a, sizeof(*store), _Alignof(litryn_story_store), (void **)&store));
    memset(store, 0, sizeof(*store));
    store->allocator = a;
    store->limit = retained_limit;
    litryn_result r = litryn_vector_init(&store->shared, a, 1, 1);
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&store->pages, a, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&store->entries, a, sizeof(story_entry), _Alignof(story_entry));
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&store->shared);
        litryn_vector_destroy(&store->pages);
        litryn_deallocate(a, store, sizeof(*store), _Alignof(litryn_story_store));
        return r;
    }
    *out = store;
    return LITRYN_OK;
}

void litryn_story_store_destroy(litryn_story_store *store)
{
    if (store)
    {
        const litryn_allocator a = store->allocator;
        store_clear(store);
        litryn_vector_destroy(&store->shared);
        litryn_vector_destroy(&store->pages);
        litryn_vector_destroy(&store->entries);
        litryn_deallocate(a, store, sizeof(*store), _Alignof(litryn_story_store));
    }
}

struct litryn_story_store_mark
{
    litryn_vector shared, pages, entries; /* entries hold a reference on each result. */
};

static void mark_entries_release(litryn_vector *entries)
{
    const story_entry *e = entries->data;
    for (size_t i = 0; i < entries->length; ++i)
    {
        story_result_release(e[i].result);
        if (e[i].whole)
        {
            story_result_release(e[i].whole);
        }
    }
    litryn_vector_destroy(entries);
}

litryn_result litryn_story_store_mark_create(litryn_story_store *store,
                                             litryn_story_store_mark **out)
{
    if (!store || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_allocator a = store->allocator;
    litryn_story_store_mark *m = NULL;
    TRY(litryn_allocate(a, sizeof(*m), _Alignof(litryn_story_store_mark), (void **)&m));
    memset(m, 0, sizeof(*m));
    litryn_result r = vector_copy(&m->shared, &store->shared, a);
    if (r == LITRYN_OK)
    {
        r = vector_copy(&m->pages, &store->pages, a);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&m->entries, a, sizeof(story_entry), _Alignof(story_entry));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve_exact(&m->entries, store->entries.length);
    }
    const story_entry *e = store->entries.data;
    for (size_t i = 0; r == LITRYN_OK && i < store->entries.length; ++i)
    {
        if (e[i].result)
        {
            ++e[i].result->references;
            if (e[i].whole)
            {
                ++e[i].whole->references;
            }
            /* A continuation is not marked: the store put back has none. */
            story_entry copy = e[i];
            copy.continued = NULL;
            copy.continued_bytes = 0;
            copy.held = false;
            (void)litryn_vector_append(&m->entries, &copy, 1); /* Reserved. */
        }
    }
    if (r != LITRYN_OK)
    {
        mark_entries_release(&m->entries);
        litryn_vector_destroy(&m->shared);
        litryn_vector_destroy(&m->pages);
        litryn_deallocate(a, m, sizeof(*m), _Alignof(litryn_story_store_mark));
        return r;
    }
    *out = m;
    return LITRYN_OK;
}

litryn_result litryn_story_store_restore(litryn_story_store *store,
                                         const litryn_story_store_mark *m)
{
    if (!store || !m)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Room first, so that a failure leaves the store as it is. */
    TRY(litryn_vector_reserve(&store->shared, m->shared.length));
    TRY(litryn_vector_reserve(&store->pages, m->pages.length));
    TRY(litryn_vector_reserve(&store->entries, m->entries.length));
    store_clear(store);
    store->shared.length = store->pages.length = 0;
    (void)litryn_vector_append(&store->shared, m->shared.data, m->shared.length);
    (void)litryn_vector_append(&store->pages, m->pages.data, m->pages.length);
    const story_entry *e = m->entries.data;
    for (size_t i = 0; i < m->entries.length; ++i)
    {
        ++e[i].result->references;
        if (e[i].whole)
        {
            ++e[i].whole->references;
        }
        (void)litryn_vector_append(&store->entries, &e[i], 1);
    }
    /* Counted as they are now: a continuation ended since frees bytes its result was counted
     * with when marked. */
    store->retained_bytes = 0;
    for (size_t i = 0; i < m->entries.length; ++i)
    {
        store->retained_bytes += e[i].result->bytes + (e[i].whole ? e[i].whole->bytes : 0);
    }
    return LITRYN_OK;
}

void litryn_story_store_mark_release(litryn_story_store *store, litryn_story_store_mark *m)
{
    if (store && m)
    {
        mark_entries_release(&m->entries);
        litryn_vector_destroy(&m->shared);
        litryn_vector_destroy(&m->pages);
        litryn_deallocate(store->allocator, m, sizeof(*m), _Alignof(litryn_story_store_mark));
    }
}

static litryn_result key_word(litryn_vector *key, litryn_u64 word)
{
    return litryn_vector_append(key, &word, sizeof(word));
}

static litryn_result key_bytes(litryn_vector *key, const void *bytes, size_t length)
{
    TRY(key_word(key, length));
    return length ? litryn_vector_append(key, bytes, length) : LITRYN_OK;
}

static litryn_result key_text(litryn_vector *key, const char *text)
{
    return key_bytes(key, text, strlen(text));
}

static litryn_result key_length(litryn_vector *key, litryn_quantity_length q)
{
    TRY(key_word(key, q.absolute.numerator));
    TRY(key_word(key, q.absolute.denominator));
    TRY(key_word(key, q.absolute.negative));
    TRY(key_word(key, q.em.numerator));
    TRY(key_word(key, q.em.denominator));
    return key_word(key, q.em.negative);
}

static litryn_result key_source(litryn_vector *key, const litryn_source *source,
                                litryn_u64 revision, litryn_authored_origin range)
{
    TRY(key_word(key, range.length));
    const size_t at = key->length;
    TRY(litryn_vector_reserve(key, at + range.length));
    TRY(litryn_source_copy(source, revision, range.start, range.length,
                           (unsigned char *)key->data + at));
    key->length = at + range.length;
    return LITRYN_OK;
}

static litryn_result key_rational(litryn_vector *key, litryn_quantity_rational q)
{
    TRY(key_word(key, q.numerator));
    TRY(key_word(key, q.denominator));
    return key_word(key, q.negative);
}

static litryn_result key_origin(const litryn_native_publication_request *q, litryn_vector *key,
                                litryn_authored_origin range);

/* One shared value as its readers see it: the exact result, never its spelling, but for a record
 * or a list, which its readers read in place: its bytes (the values those name are keyed beside
 * it, key_named_values). A library's has no bytes here: its library's digest keys them
 * (shared_key). */
static litryn_result key_value(const litryn_native_publication_request *q, litryn_vector *key,
                               const litryn_publishing_view *graph,
                               const litryn_publishing_value *v)
{
    TRY(key_text(key, v->id));
    if (v->kind == LITRYN_PUBLISHING_VALUE_STRING)
    {
        TRY(key_word(key, UINT64_C(3) << 32));
        TRY(key_text(key, graph->strings + v->string));
        return v->spelled.length ? key_origin(q, key, v->spelled) : LITRYN_OK;
    }
    if (v->kind == LITRYN_PUBLISHING_VALUE_RECORD || v->kind == LITRYN_PUBLISHING_VALUE_LIST)
    {
        TRY(key_word(key, (UINT64_C(4) + (v->kind == LITRYN_PUBLISHING_VALUE_LIST)) << 32));
        return v->spelled.length ? key_origin(q, key, v->spelled) : LITRYN_OK;
    }
    if (v->kind == LITRYN_PUBLISHING_VALUE_LINE)
    {
        /* A line, as text lines read it: every part it writes (LANGUAGE §5). */
        const litryn_line_value *l = &v->line;
        TRY(key_word(key, UINT64_C(1) << 32 | l->written));
        TRY(key_word(key, (litryn_u64)l->painted << 32 | l->rgb));
        TRY(key_length(key, l->width));
        TRY(key_length(key, l->offset));
        TRY(key_word(key, (litryn_u64)l->cap | (litryn_u64)l->join << 8 |
                              (litryn_u64)l->align << 16 | (litryn_u64)l->start << 24 |
                              (litryn_u64)l->end << 32));
        TRY(key_word(key, l->dash_count));
        const litryn_quantity_length *dash = NULL;
        size_t n = 0;
        TRY(litryn_stop_table_dash(graph->stops, l->dash, &dash, &n) && n == l->dash_count
                ? LITRYN_OK
                : LITRYN_ERROR_INVALID_ARGUMENT);
        for (size_t k = 0; k < n; ++k)
        {
            TRY(key_length(key, dash[k]));
        }
        /* A gradient paint (LANGUAGE §5): its form and each stop, after the rest, so a line in
         * one colour keys as before. */
        TRY(key_word(key, (litryn_u64)l->ink.space | (litryn_u64)l->ink.flags << 8 |
                              (litryn_u64)l->ink.spot << 16));
        const litryn_gradient_stop *stop = NULL;
        TRY(litryn_stop_table_gradient(graph->stops, l->gradient.stops, &stop, &n) &&
                    n == l->gradient.count
                ? LITRYN_OK
                : LITRYN_ERROR_INVALID_ARGUMENT);
        for (size_t k = 0; k < n; ++k)
        {
            if (!k)
            {
                TRY(key_word(key, UINT64_C(5) << 32 | n));
                TRY(key_word(key, l->gradient.radial));
                TRY(key_rational(key, l->gradient.angle));
            }
            const litryn_ink *ink = &stop[k].ink;
            TRY(key_word(key, stop[k].rgb));
            TRY(key_word(key, (litryn_u64)ink->space | (litryn_u64)ink->flags << 8 |
                                  (litryn_u64)ink->spot << 16));
            for (size_t c = 0; c < 4; ++c)
            {
                TRY(key_word(key, ink->value[c]));
            }
            TRY(key_rational(key, stop[k].at));
        }
        return LITRYN_OK;
    }
    if (v->kind == LITRYN_PUBLISHING_VALUE_COLOR || v->kind == LITRYN_PUBLISHING_VALUE_GRADIENT)
    {
        /* A colour, as paint reads it: its preview and its ink; a gradient, its form and each
         * stop (LANGUAGE §5). Text in a renamed or redefined one is painted again. */
        const bool shaded = v->kind == LITRYN_PUBLISHING_VALUE_GRADIENT;
        const litryn_gradient_stop *stop = NULL;
        size_t count = 1;
        if (shaded &&
            (!litryn_stop_table_gradient(graph->stops, v->gradient.stops, &stop, &count) ||
             count != v->gradient.count))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(key_word(key, UINT64_C(2) << 32 | (litryn_u64)shaded << 31 | count));
        if (shaded)
        {
            TRY(key_word(key, v->gradient.radial));
            TRY(key_rational(key, v->gradient.angle));
        }
        for (size_t k = 0; k < count; ++k)
        {
            const litryn_u32 rgb = shaded ? stop[k].rgb : v->rgb;
            const litryn_ink *ink = shaded ? &stop[k].ink : &v->ink;
            TRY(key_word(key, rgb));
            TRY(key_word(key, (litryn_u64)ink->space | (litryn_u64)ink->flags << 8 |
                                  (litryn_u64)ink->spot << 16));
            for (size_t c = 0; c < 4; ++c)
            {
                TRY(key_word(key, ink->value[c]));
            }
            if (shaded)
            {
                TRY(key_rational(key, stop[k].at));
            }
        }
        return LITRYN_OK;
    }
    TRY(key_word(key, v->value.kind));
    TRY(key_word(key, v->contextual));
    switch (v->value.kind)
    {
        case LITRYN_QUANTITY_SCALAR:
            return key_rational(key, v->value.as.scalar);
        case LITRYN_QUANTITY_RATIO:
            return key_rational(key, v->value.as.ratio);
        case LITRYN_QUANTITY_ANGLE:
            return key_rational(key, v->value.as.angle);
        case LITRYN_QUANTITY_LENGTH:
            return key_length(key, v->value.as.length);
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

static bool origin_within(litryn_authored_origin inner, litryn_authored_origin outer)
{
    return inner.source_entry == outer.source_entry && inner.start >= outer.start &&
           inner.start + inner.length <= outer.start + outer.length;
}

/* A Lua-valued call's value read after the graph: no source byte states it, and trust or the
 * Lua's bytes change it under unchanged text. */
static litryn_result key_reading(litryn_vector *key, const litryn_publishing_lua_reading *reading)
{
    const litryn_quantity *v = &reading->value;
    TRY(key_word(key, v->kind));
    TRY(key_word(key, reading->contextual));
    return v->kind == LITRYN_QUANTITY_LENGTH ? key_length(key, v->as.length)
                                             : key_rational(key, v->as.scalar);
}

/* The values a key build has keyed, so each is keyed once however often it is read, and the
 * values a record's bytes name are followed without recursion. */
typedef struct value_walk
{
    litryn_vector seen;  /* One byte per value of the graph. */
    litryn_vector stack; /* size_t value indexes still to key. */
} value_walk;

static litryn_result value_walk_init(value_walk *w, const litryn_publishing_view *graph,
                                     litryn_allocator allocator)
{
    *w = (value_walk){0};
    TRY(litryn_vector_init(&w->seen, allocator, 1, 1));
    litryn_result r = litryn_vector_init(&w->stack, allocator, sizeof(size_t), _Alignof(size_t));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve_exact(&w->seen, graph->value_count);
    }
    if (r == LITRYN_OK)
    {
        if (graph->value_count)
        {
            memset(w->seen.data, 0, graph->value_count);
        }
        w->seen.length = graph->value_count;
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&w->stack);
        litryn_vector_destroy(&w->seen);
    }
    return r;
}

static void value_walk_destroy(value_walk *w)
{
    litryn_vector_destroy(&w->stack);
    litryn_vector_destroy(&w->seen);
}

/* The value `first` and, unless already keyed in this build, every value a record's or a list's
 * bytes name on the way, each once (a record may name itself or one value twice), in a fixed
 * order: the key changes exactly when what its readers read does. */
static litryn_result key_named_values(const litryn_native_publication_request *q,
                                      const litryn_publishing_view *graph, litryn_vector *key,
                                      value_walk *w, size_t first)
{
    unsigned char *seen = w->seen.data;
    if (first >= graph->value_count || seen[first])
    {
        return first < graph->value_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    w->stack.length = 0;
    TRY(litryn_vector_append(&w->stack, &first, 1));
    seen[first] = 1;
    while (w->stack.length)
    {
        const size_t at = ((const size_t *)w->stack.data)[--w->stack.length];
        const litryn_publishing_value *v = &graph->values[at];
        TRY(key_value(q, key, graph, v));
        if ((v->kind != LITRYN_PUBLISHING_VALUE_RECORD &&
             v->kind != LITRYN_PUBLISHING_VALUE_LIST) ||
            !v->spelled.length)
        {
            continue;
        }
        for (size_t i = 0; i < graph->value_use_count; ++i)
        {
            const size_t named = graph->value_uses[i].value;
            if (named < graph->value_count && !seen[named] &&
                origin_within(graph->value_uses[i].origin, v->spelled))
            {
                seen[named] = 1;
                TRY(litryn_vector_append(&w->stack, &named, 1));
            }
        }
    }
    return LITRYN_OK;
}

/* Inputs every story shares. Root declarations other than stories, placed pages and shared values
 * decide styles, commands, libraries and document defaults; a change to any of them
 * retains nothing. A shared value is not such an input, but for an outline, which is a
 * declaration of geometry and keyed by its bytes. Where a story's frames or generated
 * pages read one, their resolved geometry is already in that story's key. Its Content reads it
 * through story_key. Styles, shapes, artwork and other shared declarations that read it make it
 * an input of everything they are, below, by its value and not by how it is spelled. */
static bool mentions(const litryn_vector *key, size_t from, const char *needle);

/* The natural size (LANGUAGE §5) of each file whose path the key's bytes from `from` mention:
 * an image or a group with no box written in text, or an artwork's image that sizes a use there,
 * takes it. A file only a page names reaches no story: its size is placement and paint. */
static litryn_result key_naturals(const litryn_publishing_view *graph, litryn_vector *key,
                                  size_t from)
{
    const size_t end = key->length;
    for (size_t i = 0; i < graph->resource_count; ++i)
    {
        const litryn_publishing_resource *r = &graph->resources[i];
        if (r->path[0] &&
            mentions(&(litryn_vector){.data = key->data, .length = end}, from, r->path))
        {
            TRY(key_word(key, i));
            TRY(key_length(key, r->natural[0]));
            TRY(key_length(key, r->natural[1]));
        }
    }
    /* A visual command's call in text or as a figure's picture (LANGUAGE §9) is placed at its
     * visual's natural size, which its Lua's answer, or the stand-in while untrusted, decides: no
     * source byte states it, so each such artwork's size is an input of every story. */
    for (size_t i = 0; i < graph->owner_count; ++i)
    {
        const litryn_publishing_owner *o = &graph->owners[i];
        if (o->called)
        {
            TRY(litryn_vector_append(key, o->drawn, strlen(o->drawn) + 1));
            TRY(key_word(key, o->sized));
            TRY(key_word(key, o->first + 1 == o->end));
            TRY(key_length(key, o->natural[0]));
            TRY(key_length(key, o->natural[1]));
        }
    }
    return LITRYN_OK;
}

/* holes has room for capacity origins: one per story, owner and value. An image's file supplies
 * its natural size, keyed where the declarations a key holds name its path (key_naturals); its
 * pixels are paint alone, and the scene is assembled from the current inventory on every
 * publication, by path, so no story keeps its bytes. */
static litryn_result shared_key_holes(const litryn_native_publication_request *q,
                                      const litryn_publishing_view *graph, litryn_vector *key,
                                      litryn_authored_origin *holes, size_t capacity)
{
    const litryn_source *source = q->document.document.source;
    const litryn_u64 revision = q->document.revision;
    size_t count = 0;
    for (size_t i = 0; i < graph->story_count; ++i)
    {
        if (!graph->stories[i].instance)
        {
            if (count == capacity)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            holes[count++] = graph->stories[i].declaration;
        }
    }
    for (size_t i = 0; i < graph->owner_count; ++i)
    {
        if (graph->owners[i].kind != LITRYN_PUBLISHING_OWNER_ARTWORK &&
            graph->owners[i].declaration.length)
        {
            if (count == capacity)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            holes[count++] = graph->owners[i].declaration;
        }
    }
    for (size_t i = 0; i < graph->value_count; ++i)
    {
        if (graph->values[i].spelled.length &&
            graph->values[i].kind != LITRYN_PUBLISHING_VALUE_OUTLINE)
        {
            if (count == capacity)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            holes[count++] = graph->values[i].declaration;
        }
    }
    /* By file, then offset: each file's holes cut that file's own bytes (an included file's
     * offsets are never the main file's). */
    for (size_t i = 1; i < count; ++i)
    {
        const litryn_authored_origin hole = holes[i];
        size_t k = i;
        while (k && (holes[k - 1].source_entry > hole.source_entry ||
                     (holes[k - 1].source_entry == hole.source_entry &&
                      holes[k - 1].start > hole.start)))
        {
            holes[k] = holes[k - 1];
            --k;
        }
        holes[k] = hole;
    }
    const litryn_authored_result *authored = q->document.document.authored;
    const size_t files = authored ? litryn_authored_result_source_count(authored) : 1;
    size_t at = 0;
    for (size_t file = 0; file < (files ? files : 1); ++file)
    {
        const litryn_authored_origin whole_file = {.source_entry = (litryn_u32)file};
        const litryn_source *own =
            file ? litryn_authored_result_origin_source(authored, &whole_file,
                                                        q->document.document.source_id, source)
                 : source;
        if (!own)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t length = file ? litryn_source_length(own) : q->document.source_length;
        const litryn_u64 own_revision = file ? litryn_source_revision(own) : revision;
        if (file)
        {
            TRY(key_word(key, file)); /* An included file's bytes, apart from the main file's. */
        }
        size_t cursor = 0;
        for (; at <= count; ++at)
        {
            const bool here = at < count && holes[at].source_entry == file;
            const size_t next = here ? holes[at].start : length;
            if (next > cursor)
            {
                TRY(key_source(key, own, own_revision,
                               (litryn_authored_origin){.start = cursor, .length = next - cursor}));
            }
            if (!here)
            {
                break;
            }
            if (holes[at].start + holes[at].length > cursor)
            {
                cursor = holes[at].start + holes[at].length;
            }
        }
    }
    value_walk walk;
    TRY(value_walk_init(&walk, graph, key->allocator));
    litryn_result walked = LITRYN_OK;
    for (size_t i = 0; i < graph->value_use_count && walked == LITRYN_OK; ++i)
    {
        bool in_hole = false;
        for (size_t h = 0; h < count && !in_hole; ++h)
        {
            in_hole = origin_within(graph->value_uses[i].origin, holes[h]);
        }
        if (!in_hole)
        {
            walked = key_named_values(q, graph, key, &walk, graph->value_uses[i].value);
        }
    }
    for (size_t i = 0; i < graph->lua_reading_count && walked == LITRYN_OK; ++i)
    {
        bool in_hole = false;
        for (size_t h = 0; h < count && !in_hole; ++h)
        {
            in_hole = origin_within(graph->lua_readings[i].call, holes[h]);
        }
        walked = in_hole ? LITRYN_OK : key_reading(key, &graph->lua_readings[i]);
    }
    TRY(key_naturals(graph, key, 0));
    value_walk_destroy(&walk);
    TRY(walked);
    /* A library's bytes can change under an unchanged \\use. */
    TRY(key_word(key, graph->use_count));
    for (size_t i = 0; i < graph->use_count; ++i)
    {
        TRY(key_bytes(key, graph->uses[i].digest, sizeof(graph->uses[i].digest)));
    }
    TRY(key_word(key, (litryn_u64)(uintptr_t)q->fonts));
    /* Packs a retry may since have supplied (text_layout.h). */
    TRY(key_word(key, litryn_text_layout_hyphenation_generation(q->hyphenation)));
    const litryn_typography_baseline *b = &q->document.baseline;
    TRY(key_bytes(key, b->font_family, b->font_family_length));
    TRY(key_bytes(key, b->language, b->language_length));
    TRY(key_length(key, b->font_size));
    TRY(key_word(key, b->weight));
    TRY(key_word(key, b->style));
    TRY(key_word(key, b->decoration));
    return key_word(key, q->document.registrations);
}

/* The pages and the number of stories, apart from the rest of the shared key: an edit that adds
 * or removes a page changes them (a page's furniture is a story of its own), and the stories' last
 * results, found by id, stay a source of proven pages and lines. */
static litryn_result pages_key(const litryn_publishing_view *graph, litryn_vector *key)
{
    TRY(key_word(key, graph->story_count));
    TRY(key_word(key, graph->page_count));
    for (size_t i = 0; i < graph->page_count; ++i)
    {
        TRY(key_length(key, graph->pages[i].width));
        TRY(key_length(key, graph->pages[i].height));
        for (size_t k = 0; k < 4; ++k)
        {
            TRY(key_length(key, graph->pages[i].bleed[k]));
            TRY(key_length(key, graph->pages[i].slug[k]));
        }
    }
    return LITRYN_OK;
}

/* Excluded ranges, in source order, in storage sized to the graph (DEVELOPMENT "No artificial
 * limits"). */
static litryn_result shared_key(const litryn_native_publication_request *q,
                                const litryn_publishing_view *graph, litryn_vector *key)
{
    size_t total = 0;
    const size_t counts[] = {graph->story_count, graph->owner_count, graph->value_count};
    for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); ++i)
    {
        if (counts[i] > SIZE_MAX / sizeof(litryn_authored_origin) - total)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        total += counts[i];
    }
    litryn_authored_origin *holes = NULL;
    if (total)
    {
        TRY(litryn_allocate(key->allocator, total * sizeof(*holes),
                            _Alignof(litryn_authored_origin), (void **)&holes));
    }
    const litryn_result r = shared_key_holes(q, graph, key, holes, total);
    if (holes)
    {
        litryn_deallocate(key->allocator, holes, total * sizeof(*holes),
                          _Alignof(litryn_authored_origin));
    }
    return r;
}

static bool mentions(const litryn_vector *key, size_t from, const char *needle)
{
    const size_t n = strlen(needle);
    const unsigned char *bytes = key->data;
    for (size_t i = from; i + n <= key->length; ++i)
    {
        if (!memcmp(bytes + i, needle, n))
        {
            return true;
        }
    }
    return false;
}

/* Whether a text's bytes mention a reader of the semantic index: `\\ref`, `\\contents` or
 * `\\link`, or `\\body`, whose use's body may hold one; anywhere from its first origin to its
 * last. */
static litryn_result text_mentions(const litryn_native_publication_request *q,
                                   litryn_authored_handle text, litryn_allocator allocator,
                                   bool *out)
{
    *out = false;
    const litryn_authored_result *authored = q->document.document.authored;
    if (!litryn_authored_handle_is_valid(text))
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(authored, text, &info));
    size_t start = SIZE_MAX, end = 0;
    litryn_u32 entry = 0;
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        TRY(litryn_authored_result_origin(authored, text, i, &origin));
        if (i && origin.source_entry != entry)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* A text is written in one file. */
        }
        entry = origin.source_entry;
        start = origin.start < start ? origin.start : start;
        end = origin.start + origin.length > end ? origin.start + origin.length : end;
    }
    if (start >= end)
    {
        return LITRYN_OK;
    }
    /* In the text's own file: an included file's text is read in its own bytes. */
    const litryn_authored_origin range = {
        .source_entry = entry, .start = start, .length = end - start};
    const litryn_source *own = litryn_authored_result_origin_source(
        authored, &range, q->document.document.source_id, q->document.document.source);
    if (!own)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector bytes = {0};
    TRY(litryn_vector_init(&bytes, allocator, 1, 1));
    litryn_result r =
        key_source(&bytes, own, entry ? litryn_source_revision(own) : q->document.revision,
                   (litryn_authored_origin){.start = start, .length = end - start});
    if (r == LITRYN_OK)
    {
        *out = mentions(&bytes, 0, "\\ref") || mentions(&bytes, 0, "\\contents") ||
               mentions(&bytes, 0, "\\link") || mentions(&bytes, 0, "\\body");
    }
    litryn_vector_destroy(&bytes);
    return r;
}

/* An origin's bytes in its own file: an included file's (with its entry, apart from the main
 * file's) are never read at the main file's offsets. */
static litryn_result key_origin(const litryn_native_publication_request *q, litryn_vector *key,
                                litryn_authored_origin range)
{
    if (!range.source_entry)
    {
        return key_source(key, q->document.document.source, q->document.revision, range);
    }
    const litryn_source *own = litryn_authored_result_origin_source(
        q->document.document.authored, &range, q->document.document.source_id,
        q->document.document.source);
    if (!own)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(key_word(key, range.source_entry));
    return key_source(key, own, litryn_source_revision(own), range);
}

/* The bytes of a text, from its first origin to its last, in its own file; a word 0 for none. */
static litryn_result key_text_of(const litryn_native_publication_request *q, litryn_vector *key,
                                 litryn_authored_handle text)
{
    const litryn_authored_result *authored = q->document.document.authored;
    litryn_authored_node_info info = {0};
    if (litryn_authored_handle_is_valid(text))
    {
        TRY(litryn_authored_result_node(authored, text, &info));
    }
    TRY(key_word(key, info.origin_count));
    litryn_authored_origin range = {.start = SIZE_MAX};
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        TRY(litryn_authored_result_origin(authored, text, i, &origin));
        if (i && origin.source_entry != range.source_entry)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* A text is written in one file. */
        }
        const size_t end = range.start == SIZE_MAX ? 0 : range.start + range.length;
        range.source_entry = origin.source_entry;
        range.start = origin.start < range.start ? origin.start : range.start;
        range.length =
            (origin.start + origin.length > end ? origin.start + origin.length : end) - range.start;
    }
    return info.origin_count ? key_origin(q, key, range) : LITRYN_OK;
}

/* One story's own inputs, in graph order: its declaration, where it sits, and what it reads from
 * the semantic index: its own numbers always, the whole index once it refers to anything. Repeated
 * text reads its page's label and the last page's, and a running head where each heading was set
 * relative to its page. */
static litryn_result story_key(const litryn_native_publication_request *q,
                               const litryn_publishing_view *graph, size_t story,
                               const litryn_semantic_placements *placed, litryn_vector *key)
{
    const litryn_publishing_story *s = &graph->stories[story];
    TRY(key_word(key, story));
    const size_t body = key->length;
    const litryn_authored_origin declared_range = s->instance ? s->whole : s->declaration;
    TRY(key_origin(q, key, declared_range));
    TRY(key_naturals(graph, key, body));
    value_walk walk;
    TRY(value_walk_init(&walk, graph, key->allocator));
    litryn_result walked = LITRYN_OK;
    for (size_t i = 0; i < graph->value_use_count && walked == LITRYN_OK; ++i)
    {
        if (origin_within(graph->value_uses[i].origin, declared_range))
        {
            walked = key_named_values(q, graph, key, &walk, graph->value_uses[i].value);
        }
    }
    value_walk_destroy(&walk);
    TRY(walked);
    for (size_t i = 0; i < graph->lua_reading_count; ++i)
    {
        if (origin_within(graph->lua_readings[i].call, declared_range))
        {
            TRY(key_reading(key, &graph->lua_readings[i]));
        }
    }
    for (size_t at = s->first_frame; at != SIZE_MAX; at = graph->frames[at].next)
    {
        const litryn_publishing_frame *f = &graph->frames[at];
        TRY(key_word(key, at));
        TRY(key_word(key, f->page));
        TRY(key_word(key, f->occurrence));
        TRY(key_word(key, f->columns));
        TRY(key_word(key, f->column_balance));
        TRY(key_word(key, f->vertical_align)); /* Its lines' place. */
        TRY(key_word(key, f->first_baseline));
        TRY(key_length(key, f->first_baseline_length));
        for (size_t i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
        {
            TRY(key_length(key, f->lengths[i]));
        }
        /* A shaped frame's outline: its segments and bounds; a path
         * frame's reach, side, alignment and effect too. */
        TRY(key_word(key, f->shaped));
        TRY(key_word(key, f->along));
        if (f->along)
        {
            TRY(key_word(key, f->path_bottom));
            TRY(key_word(key, f->path_align));
            TRY(key_word(key, f->path_effect));
            const int64_t reach[3] = {f->along_start, f->along_end, f->along_length};
            for (size_t j = 0; j < 3; ++j)
            {
                /* Each in two halves, whatever a size's width. */
                TRY(key_word(key, (size_t)((litryn_u64)reach[j] >> 32)));
                TRY(key_word(key, (size_t)((litryn_u64)reach[j] & 0xffffffffu)));
            }
        }
        if (f->shaped && f->shape < graph->shape_count)
        {
            const litryn_publishing_shape *outline = &graph->shapes[f->shape];
            TRY(key_word(key, outline->segment_count));
            for (size_t k = 0; k < outline->segment_count; ++k)
            {
                const litryn_path_segment *g = &graph->path_segments[outline->segments + k];
                TRY(key_word(key, g->verb));
                for (size_t j = 0; j < 3; ++j)
                {
                    TRY(key_word(key, (size_t)g->x[j]));
                    TRY(key_word(key, (size_t)g->y[j]));
                }
            }
            for (size_t j = 0; j < 4; ++j)
            {
                TRY(key_word(key, (size_t)f->shape_box[j]));
            }
        }
        /* The text wraps reaching its columns: a shape moved on its page
         * recomposes the stories it wraps. */
        for (size_t column = 0; column < f->columns; ++column)
        {
            /* Every one, however many: up to 16 read in place, as most columns are, more
             * counted and then read whole. */
            litryn_publishing_wrap_block small[16], *blocks = small;
            size_t count = 0;
            TRY(litryn_publishing_wraps(q->document.document.publishing, at, column, small,
                                        sizeof(small) / sizeof(*small), &count));
            TRY(key_word(key, count));
            litryn_result read = LITRYN_OK;
            if (count > sizeof(small) / sizeof(*small))
            {
                if (count > SIZE_MAX / sizeof(*blocks))
                {
                    return LITRYN_ERROR_OVERFLOW;
                }
                blocks = NULL;
                read = litryn_allocate(key->allocator, count * sizeof(*blocks),
                                       _Alignof(litryn_publishing_wrap_block), (void **)&blocks);
                size_t written = 0;
                read = read == LITRYN_OK
                           ? litryn_publishing_wraps(q->document.document.publishing, at, column,
                                                     blocks, count, &written)
                           : read;
                read = read == LITRYN_OK && written != count ? LITRYN_ERROR_INVALID_ARGUMENT : read;
            }
            for (size_t k = 0; read == LITRYN_OK && k < count; ++k)
            {
                read = key_word(key, (size_t)blocks[k].top);
                read = read == LITRYN_OK ? key_word(key, (size_t)blocks[k].bottom) : read;
                read = read == LITRYN_OK ? key_word(key, (size_t)blocks[k].left) : read;
                read = read == LITRYN_OK ? key_word(key, (size_t)blocks[k].right) : read;
                read = read == LITRYN_OK ? key_word(key, blocks[k].column) : read;
            }
            if (blocks && blocks != small)
            {
                litryn_deallocate(key->allocator, blocks, count * sizeof(*blocks),
                                  _Alignof(litryn_publishing_wrap_block));
            }
            TRY(read);
            /* Its outline wraps: their rings in the frame's coordinates, gaps and sides. */
            litryn_vector rings, outlines;
            TRY(litryn_vector_init(&rings, key->allocator, sizeof(litryn_path_segment),
                                   _Alignof(litryn_path_segment)));
            litryn_result r = litryn_vector_init(&outlines, key->allocator,
                                                 sizeof(litryn_publishing_wrap_outline),
                                                 _Alignof(litryn_publishing_wrap_outline));
            r = r == LITRYN_OK ? litryn_publishing_wrap_outlines(q->document.document.publishing,
                                                                 at, column, &rings, &outlines)
                               : r;
            r = r == LITRYN_OK ? key_word(key, outlines.length) : r;
            const litryn_publishing_wrap_outline *o = outlines.data;
            for (size_t k = 0; r == LITRYN_OK && k < outlines.length; ++k)
            {
                r = key_word(key, o[k].keep);
                for (size_t g = 0; r == LITRYN_OK && g < 4; ++g)
                {
                    r = key_word(key, (size_t)o[k].gap[g]);
                }
                r = r == LITRYN_OK ? key_word(key, o[k].count) : r;
            }
            const litryn_path_segment *seg = rings.data;
            for (size_t k = 0; r == LITRYN_OK && k < rings.length; ++k)
            {
                r = key_word(key, (size_t)seg[k].verb);
                r = r == LITRYN_OK ? key_word(key, (size_t)seg[k].x[0]) : r;
                r = r == LITRYN_OK ? key_word(key, (size_t)seg[k].y[0]) : r;
            }
            litryn_vector_destroy(&rings);
            litryn_vector_destroy(&outlines);
            TRY(r);
        }
    }
    /* Evaluated when any story can generate: a call elsewhere renumbers this story. */
    const litryn_semantic_index *index =
        q->document.document.semantics
            ? q->document.document.semantics
            : litryn_publishing_semantics(q->document.document.publishing);
    const litryn_semantic_entry *entries = index->entries.data;
    /* Repeated text's declaration is its frame's options and its text; a `\\body` there shows its
     * use's body (LANGUAGE §3), whose bytes it reads too, and which may read the index. */
    bool reads_index = mentions(key, body, "\\ref") || mentions(key, body, "\\contents") ||
                       mentions(key, body, "\\link");
    if (s->instance && !reads_index)
    {
        TRY(text_mentions(q, s->body, key->allocator, &reads_index));
    }
    if (s->instance && s->instance <= graph->instance_count)
    {
        const size_t use = graph->instances[s->instance - 1].placement;
        const litryn_authored_handle shown = use < graph->placement_count
                                                 ? graph->placements[use].body
                                                 : litryn_authored_handle_null();
        TRY(key_text_of(q, key, shown));
        /* And the strings it gives its artwork's string inputs, which its text may show. */
        for (size_t k = 0; k < graph->input_string_count; ++k)
        {
            if (graph->input_strings[k].placement == use)
            {
                TRY(key_word(key, graph->input_strings[k].input));
                TRY(key_text(key, graph->strings + graph->input_strings[k].string));
            }
        }
    }
    if (s->instance && s->instance <= graph->instance_count && graph->page_count)
    {
        const size_t page = graph->instances[s->instance - 1].page;
        TRY(key_text(key, page < graph->page_count ? graph->pages[page].label : ""));
        TRY(key_text(key, graph->pages[graph->page_count - 1].label));
        const litryn_semantic_placement *at = placed ? placed->items : NULL;
        for (size_t k = 0; reads_index && placed && k < placed->count; ++k)
        {
            TRY(key_word(key, at[k].entry));
            TRY(key_word(key, at[k].page < page ? 0 : at[k].page == page ? 1 : 2));
        }
    }
    for (size_t i = 0; i < index->entries.length; ++i)
    {
        if (!reads_index && entries[i].story != story)
        {
            continue;
        }
        TRY(key_word(key, entries[i].kind));
        TRY(key_word(key, entries[i].story));
        TRY(key_word(key, entries[i].level));
        TRY(key_word(key, entries[i].numbered));
        TRY(key_word(key, entries[i].reading));
        TRY(key_text(key, entries[i].label));
        TRY(key_text(key, entries[i].number));
        TRY(key_text(key, entries[i].title));
    }
    /* A reference may name a page, frame, story or paginate (LANGUAGE §8): whether an id is
     * one decides what it shows, so a story that refers to anything reads every such id. */
    for (size_t i = 0; reads_index && i < graph->page_count; ++i)
    {
        TRY(key_text(key, graph->pages[i].occurrence ? "" : graph->pages[i].id));
    }
    for (size_t i = 0; reads_index && i < graph->source_frame_count; ++i)
    {
        TRY(key_text(key, graph->frames[i].id));
    }
    for (size_t i = 0; reads_index && i < graph->source_story_count; ++i)
    {
        TRY(key_text(key, graph->stories[i].id));
    }
    for (size_t i = 0; reads_index && i < graph->sequence_count; ++i)
    {
        TRY(key_text(key, graph->sequences[i].id));
    }
    return LITRYN_OK;
}

/* Where each `\\page-number` the story's own text read was set: its generated text's first
 * logical byte, found by its context's owner, the reading invocation, in a local display line. One
 * not set (overset) records no line, and its key is in no table. */
static litryn_result place_fields(const litryn_vector *reads,
                                  const litryn_authored_result *authored,
                                  const litryn_text_itemization_view *items,
                                  const litryn_native_presentation *child, size_t story,
                                  litryn_vector *out)
{
    const litryn_semantic_page *read = reads->data;
    litryn_text_display_view display = {0};
    bool shown = false;
    for (size_t k = 0; k < reads->length; ++k)
    {
        if (read[k].label[0] != '@')
        {
            continue;
        }
        if (!shown)
        {
            if (!child->frame)
            {
                return LITRYN_OK;
            }
            TRY(litryn_text_display_get(litryn_render_frame_display(child->frame), &display));
            shown = true;
        }
        /* A generated field's key names its call's place and its ordinal there, `@n+k:story`;
         * its line is the one holding the context that call and ordinal mark. */
        const char *plus = strchr(read[k].label, '+');
        const char *colon = strchr(read[k].label, ':');
        const bool generated = plus && colon && plus < colon;
        size_t ordinal = 0;
        for (const char *d = plus; generated && ++d < colon;)
        {
            ordinal = ordinal * 10 + (size_t)(*d - '0');
        }
        size_t logical = SIZE_MAX, at = 0;
        for (size_t m = 0; m < items->mapping_count && logical == SIZE_MAX; ++m)
        {
            const litryn_text_mapping mapping = litryn_text_mapping_at(items, &at, m);
            if (!mapping.generated_length)
            {
                continue;
            }
            /* Generated text has no source; its context's owner is the invocation. */
            litryn_typography_context context;
            litryn_authored_origin owner = {0};
            TRY(litryn_typography_get_context(items->typography, mapping.context, &context));
            if (generated)
            {
                if (context.field_call.length && context.field_ordinal == ordinal &&
                    context.field_call.start == read[k].origin.start &&
                    context.field_call.length == read[k].origin.length)
                {
                    logical = mapping.logical_start;
                }
                continue;
            }
            if (litryn_authored_handle_is_valid(context.owner) &&
                litryn_authored_result_origin(authored, context.owner, 0, &owner) == LITRYN_OK &&
                owner.start == read[k].origin.start && owner.length == read[k].origin.length)
            {
                logical = mapping.logical_start;
            }
        }
        for (size_t line = 0; logical != SIZE_MAX && line < display.line_count; ++line)
        {
            const size_t start = display.lines[line].logical_start;
            if (logical >= start && logical - start < display.lines[line].logical_length)
            {
                const page_field field = {.story = story, .line = line, .key = read[k].label};
                TRY(litryn_vector_append(out, &field, 1));
                break;
            }
        }
    }
    return LITRYN_OK;
}

/* Append a kept story's page fields, as the story it now is, their keys held in `names`. */
static litryn_result fields_add(litryn_vector *all, const litryn_vector *fields, size_t story,
                                litryn_held_text *names)
{
    const size_t first = all->length;
    if (fields->length)
    {
        TRY(litryn_vector_append(all, fields->data, fields->length));
    }
    for (size_t k = first; k < all->length; ++k)
    {
        page_field *field = (page_field *)all->data + k;
        field->story = story;
        const litryn_result held = litryn_held_text_copy(names, field->key, &field->key);
        if (held != LITRYN_OK)
        {
            all->length = first;
            return held;
        }
    }
    return LITRYN_OK;
}

/* Whether a kept result has every page exact that a request wants (PUBLISHING "Pending pages"):
 * it is whole, or stopped no earlier than a stopped request. */
static bool covers(const litryn_story_result *kept, size_t exact_pages)
{
    litryn_text_display_view v;
    return kept->native.frame &&
           litryn_text_display_get(litryn_render_frame_display(kept->native.frame), &v) ==
               LITRYN_OK &&
           (v.exact_pages == v.page_count || (exact_pages && v.exact_pages >= exact_pages));
}

/* Whether every page value a kept story read is what the table now gives. */
static bool reads_hold(const litryn_semantic_pages *table, const litryn_vector *reads)
{
    const litryn_semantic_page *read = reads->data;
    for (size_t k = 0; k < reads->length; ++k)
    {
        if (strcmp(litryn_semantic_page_of(table, read[k].label), read[k].page))
        {
            return false;
        }
    }
    return true;
}

/* Lists a story's calls to no command and problems in the report, each once (a style's option
 * left out is met by each story its style reaches), their origins moved by `shift` and their names
 * held in `names`, which the story's result may not outlive. */
static litryn_result unknown_add(litryn_native_publication_report *report,
                                 const litryn_semantic_issue *issues, size_t count,
                                 litryn_i64 shift, litryn_held_text *names)
{
    const size_t room = sizeof(report->unknown) / sizeof(report->unknown[0]);
    for (size_t u = 0; u < count; ++u)
    {
        litryn_semantic_issue met = issues[u];
        met.origin.start = (size_t)((litryn_i64)met.origin.start + shift);
        bool listed = false;
        for (size_t k = 0; k < report->unknown_count && k < room; ++k)
        {
            listed |= report->unknown[k].kind == met.kind && report->unknown[k].code == met.code &&
                      report->unknown[k].origin.source_entry == met.origin.source_entry &&
                      report->unknown[k].origin.start == met.origin.start;
        }
        if (listed)
        {
            continue;
        }
        if (report->unknown_count < room)
        {
            TRY(litryn_held_text_copy(names, met.label, &met.label));
            report->unknown[report->unknown_count] = met;
        }
        ++report->unknown_count;
    }
    return LITRYN_OK;
}

/* Append a story's reads to `all`, their origins moved to this revision and their labels and
 * page labels held in `names`. */
static litryn_result reads_add(litryn_vector *all, const litryn_vector *reads, litryn_i64 shift,
                               litryn_held_text *names)
{
    const size_t first = all->length;
    if (reads->length)
    {
        TRY(litryn_vector_append(all, reads->data, reads->length));
    }
    litryn_semantic_page *added = (litryn_semantic_page *)all->data + first;
    for (size_t k = 0; k < reads->length; ++k)
    {
        added[k].origin.start = (size_t)((litryn_i64)added[k].origin.start + shift);
        litryn_result held = litryn_held_text_copy(names, added[k].label, &added[k].label);
        if (held == LITRYN_OK)
        {
            held = litryn_held_text_copy(names, added[k].page, &added[k].page);
        }
        if (held != LITRYN_OK)
        {
            all->length = first;
            return held;
        }
    }
    return LITRYN_OK;
}

/* Where each heading of the index the stories read was set: its text owner's presentation names
 * its rank among the story's entries and its first line, and the graph that line's page. In the
 * index's logical order; headings not read, not printed or not placed are absent. */
static litryn_result place_headings(litryn_native_publication *p,
                                    const litryn_native_publication_request *q,
                                    const litryn_publishing_view *graph,
                                    const litryn_native_presentation *const *owners)
{
    p->placed.length = 0;
    p->placements = (litryn_semantic_placements){0};
    const litryn_semantic_index *index =
        q->document.document.semantics
            ? q->document.document.semantics
            : litryn_publishing_semantics(q->document.document.publishing);
    const litryn_semantic_entry *entries = index->entries.data;
    size_t first = 0;
    for (size_t e = 0; e < index->entries.length; ++e)
    {
        const litryn_semantic_entry *entry = &entries[e];
        if (!e || entries[e - 1].story != entry->story)
        {
            first = e; /* A story's entries are one stretch. */
        }
        const size_t story = entry->story;
        if (entry->kind != LITRYN_SEMANTIC_HEADING || !entry->reading || entry->non_printing ||
            story >= graph->source_story_count || !owners[story] || !owners[story]->frame)
        {
            continue;
        }
        const litryn_native_heading *headings = owners[story]->headings.data;
        size_t lo = 0, hi = owners[story]->headings.length;
        while (lo < hi)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (headings[mid].rank < e - first)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        if (lo == owners[story]->headings.length || headings[lo].rank != e - first ||
            headings[lo].line == SIZE_MAX)
        {
            continue;
        }
        litryn_text_display_view display;
        TRY(litryn_text_display_get(litryn_render_frame_display(owners[story]->frame), &display));
        const size_t line = headings[lo].line;
        if (!display.line_frames || line >= display.line_count ||
            display.line_frames[line] >= graph->frame_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_semantic_placement placed = {
            .entry = e, .page = graph->frames[display.line_frames[line]].page};
        TRY(litryn_vector_append(&p->placed, &placed, 1));
    }
    p->placements =
        (litryn_semantic_placements){.items = p->placed.data, .count = p->placed.length};
    return LITRYN_OK;
}

/* Replay a retained story's whole accounting, exactly as its capture debited, or decline it. */
static litryn_result story_retained(litryn_native_publication *p,
                                    litryn_native_publication_report *report,
                                    const litryn_story_result *r, bool *admitted)
{
    *admitted = false;
    if (r->peak > p->cap - p->live)
    {
        return LITRYN_OK;
    }
    /* Copies, since a refusal here must leave the running allowances as they were. */
    litryn_document_limits document = report->document_remaining;
    litryn_native_capture_limits capture = report->capture_remaining;
    litryn_evaluated_limits projection = report->projection_remaining;
    if (document_debit(&document, &r->document, 0) != LITRYN_OK ||
        capture_debit(&capture, &projection, &r->input, &r->native, &r->report) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    report->document_remaining = document;
    report->capture_remaining = capture;
    report->projection_remaining = projection;
    p->live += r->bytes;
    p->peak = p->live > p->peak ? p->live : p->peak;
    *admitted = true;
    return LITRYN_OK;
}

typedef struct anchoring
{
    const litryn_publishing *graph;
    size_t story;
    const litryn_document_result *document;
    const litryn_authored_result *authored; /* The one the document was evaluated from. */
    unsigned *after;                        /* NULL: no places are asked for. */
    litryn_native_page_marks *marks;        /* NULL: no marks are asked for. */
} anchoring;

/* The layout of a capture, before it is released: the written pages of the flows its story
 * continues and what breaks made of their occurrences (defined with the sizing pass). */
static litryn_result anchor_layout(void *user, const litryn_text_display *display,
                                   const unsigned char *breaks, size_t break_count);

typedef struct counts_check
{
    const litryn_publishing_view *graph;
    size_t story;
} counts_check;

static bool counts_held(void *user, const litryn_text_layout_report *layout);

static litryn_result produce(litryn_native_publication *p,
                             const litryn_native_publication_request *q,
                             const litryn_publishing_view *graph,
                             litryn_native_publication_report *report)
{
    TRY(litryn_vector_init(&p->children, p->allocator, sizeof(publication_child),
                           _Alignof(publication_child)));
    TRY(litryn_vector_init(&p->source, p->allocator, 1, 1));
    TRY(litryn_vector_reserve(&p->children, graph->story_count));
    TRY(litryn_vector_reserve(&p->source, q->document.source_length));
    TRY(litryn_source_copy(q->document.document.source, q->document.revision, 0,
                           q->document.source_length, p->source.data));
    p->source.length = q->document.source_length;
    p->request = *q;
    p->request.document.document.publishing = NULL;
    p->request.marks = NULL; /* The caller's, read only while this produces. */
    TRY(litryn_vector_init(&p->page_table, p->allocator, sizeof(litryn_semantic_page),
                           _Alignof(litryn_semantic_page)));
    TRY(litryn_vector_init(&p->page_reads, p->allocator, sizeof(litryn_semantic_page),
                           _Alignof(litryn_semantic_page)));
    TRY(litryn_vector_init(&p->story_reads, p->allocator, sizeof(litryn_semantic_page),
                           _Alignof(litryn_semantic_page)));
    TRY(litryn_vector_init(&p->fields, p->allocator, sizeof(page_field), _Alignof(page_field)));
    litryn_held_text_init(&p->page_names, p->allocator);
    {
        const litryn_semantic_pages *given = q->document.document.pages;
        if (given && given->count)
        {
            litryn_vector given_rows = {.data = (void *)(uintptr_t)given->items,
                                        .length = given->count};
            TRY(reads_add(&p->page_table, &given_rows, 0, &p->page_names));
        }
        /* Without a table every page reference reads the first pass's assumption. */
        p->pages = (litryn_semantic_pages){.items = p->page_table.data,
                                           .count = p->page_table.length,
                                           .placed = given && given->placed,
                                           .names = &p->page_names};
        p->request.document.document.pages = &p->pages;
    }
    TRY(litryn_vector_init(&p->request_reuse, p->allocator, sizeof(litryn_paragraph_reuse *),
                           _Alignof(litryn_paragraph_reuse *)));
    TRY(litryn_vector_init(&p->owners, p->allocator, sizeof(const litryn_native_presentation *),
                           _Alignof(const litryn_native_presentation *)));
    TRY(litryn_vector_init(&p->retained, p->allocator, sizeof(bool), _Alignof(bool)));
    if (q->reuse && q->reuse_count)
    {
        TRY(litryn_vector_append(&p->request_reuse, q->reuse, q->reuse_count));
    }
    p->request.reuse = q->reuse ? p->request_reuse.data : NULL;
    TRY(litryn_vector_reserve_exact(&p->owners, graph->story_count));
    TRY(litryn_vector_reserve_exact(&p->retained, graph->story_count));
    p->owners.length = p->retained.length = graph->story_count;
    if (graph->story_count)
    {
        memset(p->owners.data, 0, graph->story_count * sizeof(const litryn_native_presentation *));
        memset(p->retained.data, 0, graph->story_count * sizeof(bool));
    }
    const litryn_native_presentation **owners = p->owners.data;
    bool *retained = p->retained.data;
    litryn_story_store *store = q->reference_search ? NULL : q->stories;
    if (store)
    {
        /* An input every story reads changed: nothing retained can be trusted. Pages or the
         * number of stories alone changed: no story is replayed whole, but each last result stays
         * the one its story's capture takes proven pages and lines from. */
        litryn_vector shared = {0}, pages = {0};
        TRY(litryn_vector_init(&shared, p->allocator, 1, 1));
        litryn_result r = litryn_vector_init(&pages, p->allocator, 1, 1);
        if (r == LITRYN_OK)
        {
            r = shared_key(q, graph, &shared);
        }
        if (r == LITRYN_OK)
        {
            r = pages_key(graph, &pages);
        }
        if (r == LITRYN_OK && !same_key(&shared, &store->shared))
        {
            store_clear(store);
            r = key_replace(&store->shared, &shared);
        }
        if (r == LITRYN_OK && !same_key(&pages, &store->pages))
        {
            store_unkeyed(store);
            r = key_replace(&store->pages, &pages);
        }
        litryn_vector_destroy(&pages);
        litryn_vector_destroy(&shared);
        TRY(r);
    }
    TRY(litryn_vector_init(&p->placed, p->allocator, sizeof(litryn_semantic_placement),
                           _Alignof(litryn_semantic_placement)));
    for (size_t i = 0; i < graph->story_count; ++i)
    {
        if (i == graph->source_story_count)
        {
            /* Every text owner is composed: where their headings were set is known. */
            TRY(place_headings(p, q, graph, owners));
            p->request.document.document.placements = &p->placements;
        }
        report->story = i;
        litryn_document_report_release(&report->document);
        report->document = (litryn_document_report){0};
        report->native = (litryn_native_report){0};
        if (!document_available(&report->document_remaining) ||
            !capture_available(&report->capture_remaining, &report->projection_remaining))
        {
            return LITRYN_ERROR_LIMIT;
        }
        const bool eligible = store != NULL;
        /* Repeated text has its record as its declaration, and reads its page number, which its
         * frame's page in the key states. */
        const size_t declared = graph->stories[i].instance ? graph->stories[i].whole.start
                                                           : graph->stories[i].declaration.start;
        litryn_vector key = {0};
        size_t entry = SIZE_MAX, alternate = SIZE_MAX;
        if (eligible)
        {
            TRY(litryn_vector_init(&key, store->allocator, 1, 1));
            const litryn_result keyed = story_key(
                q, graph, i, i >= graph->source_story_count ? &p->placements : NULL, &key);
            if (keyed != LITRYN_OK)
            {
                litryn_vector_destroy(&key);
                return keyed;
            }
            const story_entry *entries = store->entries.data;
            for (size_t k = 0; k < store->entries.length; ++k)
            {
                if (entries[k].result && !strcmp(entries[k].result->id, graph->stories[i].id))
                {
                    *(entries[k].assumed ? &alternate : &entry) = k;
                }
            }
        }
        if (entry != SIZE_MAX || alternate != SIZE_MAX)
        {
            litryn_story_result *kept = NULL;
            bool admitted = false;
            const size_t candidates[2] = {entry, alternate};
            for (size_t c = 0; c < 2 && !admitted; ++c)
            {
                if (candidates[c] == SIZE_MAX)
                {
                    continue;
                }
                kept = ((story_entry *)store->entries.data)[candidates[c]].result;
                if (kept->key.length == key.length &&
                    !memcmp(kept->key.data, key.data, key.length) &&
                    reads_hold(&p->pages, &kept->reads) && covers(kept, p->stop))
                {
                    const litryn_result replayed = story_retained(p, report, kept, &admitted);
                    if (replayed != LITRYN_OK)
                    {
                        litryn_vector_destroy(&key);
                        return replayed;
                    }
                }
            }
            if (admitted)
            {
                /* The same stop again keeps what its captures past it continue. */
                if (entry != SIZE_MAX)
                {
                    story_entry *e = (story_entry *)store->entries.data + entry;
                    e->held |= e->continued && same_key(&e->continued->key, &key);
                }
                litryn_vector_destroy(&key);
                report->document = kept->document;
                report->native = kept->report;
                /* Its counts stand for it; its time was spent in the publication that captured it.
                 */
                litryn_native_report replayed_report = kept->report;
                memset(replayed_report.cpu_us, 0, sizeof(replayed_report.cpu_us));
                report->native = replayed_report;
                TRY(report_add(&report->total, &replayed_report));
                publication_child owned = {.shared = kept,
                                           .current = &kept->native,
                                           .retained = true,
                                           .shift = (litryn_i64)declared - (litryn_i64)kept->start};
                ++kept->references;
                owned.declaration = graph->stories[i].declaration;
                litryn_result appended =
                    litryn_held_text_copy(&p->names, graph->stories[i].id, &owned.id);
                if (appended == LITRYN_OK)
                {
                    appended = reads_add(&p->page_reads, &kept->reads, owned.shift, &p->page_names);
                }
                if (appended == LITRYN_OK)
                {
                    appended = fields_add(&p->fields, &kept->fields, i, &p->page_names);
                }
                /* Its problems are listed as when it was captured, where its source now stands. */
                report->problems += kept->problems;
                if (appended == LITRYN_OK)
                {
                    appended = unknown_add(report, kept->unknown.data, kept->unknown.length,
                                           owned.shift, &p->names);
                }
                if (appended == LITRYN_OK)
                {
                    appended = litryn_vector_append(&p->children, &owned, 1);
                }
                if (appended != LITRYN_OK)
                {
                    story_result_release(kept);
                    return appended;
                }
                owners[i] = &kept->native;
                retained[i] = true;
                ++report->completed;
                ++report->stories_retained;
                continue;
            }
        }
        /* A stopped capture of the same inputs: this one, wanting more pages, continues its
         * layout (PUBLISHING "Pending pages"). */
        const litryn_story_result *continuing = NULL;
        if (entry != SIZE_MAX && q->pages != LITRYN_PUBLICATION_REUSE_OFF)
        {
            const litryn_story_result *c =
                ((const story_entry *)store->entries.data)[entry].continued;
            if (c && c->native.continuation && same_key(&c->key, &key) &&
                reads_hold(&p->pages, &c->reads))
            {
                continuing = c;
            }
        }
        litryn_document_request request = q->document;
        request.document.story = i;
        request.document.placements = i >= graph->source_story_count ? &p->placements : NULL;
        p->story_reads.length = 0;
        litryn_semantic_pages story_pages = p->pages;
        story_pages.reads = &p->story_reads;
        story_pages.names = &p->page_names;
        request.document.pages = &story_pages;
        request.limits = report->document_remaining;
        /* Paragraphs are recorded for, and taken from, the story's last itemization of this
         * authored lineage; its chunks are the store's, which outlives both. */
        if (eligible && q->pages != LITRYN_PUBLICATION_REUSE_OFF)
        {
            const litryn_story_result *last =
                entry != SIZE_MAX ? ((const story_entry *)store->entries.data)[entry].result : NULL;
            request.text = (litryn_text_reuse){
                .previous = last && last->lineage == q->authored_lineage ? last->chunks : NULL,
                .locate = locate_text,
                .locate_user = (void *)(uintptr_t)request.document.authored,
                .chunks = store->allocator};
            take_local(&request, q, last);
        }
        else
        {
            /* A view may move to a later publication with its frame: never this one's own
             * counting allocator. */
            request.text.chunks = p->caller;
        }
        litryn_document_report document = {0};
        litryn_result r = litryn_document_evaluate(p->allocator, &request, &document);
        if (r == LITRYN_OK)
        {
            r = report_document(p->caller, &report->document, &document);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_native_document_refusal(&document);
        }
        if (r == LITRYN_OK && q->pages == LITRYN_PUBLICATION_REUSE_VERIFY)
        {
            r = verify_kept(p->allocator, &request, &document);
        }
        const size_t calls = r == LITRYN_OK ? litryn_document_call_count(document.result) : 0;
        if (r == LITRYN_OK)
        {
            r = document_debit(&report->document_remaining, &document, calls);
            report->problems += litryn_document_problem_count(document.result);
            const size_t unknown = litryn_document_unknown_count(document.result);
            r = unknown_add(report, unknown ? litryn_document_unknown(document.result, 0) : NULL,
                            unknown, 0, &p->names);
        }
        if (r == LITRYN_OK)
        {
            r = reads_add(&p->page_reads, &p->story_reads, 0, &p->page_names);
        }
        /* Retain only what nothing outside its key can change: no extension ran for it. */
        litryn_story_result *made = NULL;
        /* Nor a needs-trust stand-in: trusted, the same key holds what its call makes. A
         * problem's stand-in is its bytes, and whether a call names a command is the declarations'
         * (the shared key's), so it is retained, and its paragraphs reused, as any text. */
        /* Nor one that read a declaration's option as not written: its key holds the text, not
         * that option. */
        if (r == LITRYN_OK && eligible && !calls &&
            litryn_document_stand_in_count(document.result) ==
                litryn_document_problem_count(document.result) &&
            !litryn_document_left_out(document.result))
        {
            r = litryn_allocate(store->allocator, sizeof(*made), _Alignof(litryn_story_result),
                                (void **)&made);
            if (r == LITRYN_OK)
            {
                memset(made, 0, sizeof(*made));
                made->store = store;
                made->references = 1;
                made->charged = p;
                made->key = key;
                key = (litryn_vector){0};
                made->start = declared;
            }
        }
        const litryn_allocator child_allocator =
            made ? (litryn_allocator){made, story_allocate, story_release} : p->allocator;
        if (r == LITRYN_OK && made)
        {
            /* Charged to the result like its capture, in bytes it outlives this publication by. */
            litryn_held_text_init(&made->page_names, child_allocator);
            r = litryn_vector_init(&made->reads, child_allocator, sizeof(litryn_semantic_page),
                                   _Alignof(litryn_semantic_page));
            if (r == LITRYN_OK)
            {
                r = reads_add(&made->reads, &p->story_reads, 0, &made->page_names);
            }
            r = r == LITRYN_OK ? litryn_vector_init(&made->unknown, child_allocator,
                                                    sizeof(litryn_semantic_issue),
                                                    _Alignof(litryn_semantic_issue))
                               : r;
            made->problems = litryn_document_problem_count(document.result);
            for (size_t u = 0; r == LITRYN_OK && u < litryn_document_unknown_count(document.result);
                 ++u)
            {
                litryn_semantic_issue issue = *litryn_document_unknown(document.result, u);
                r = litryn_held_text_copy(&made->page_names, issue.label, &issue.label);
                r = r == LITRYN_OK ? litryn_vector_append(&made->unknown, &issue, 1) : r;
            }
        }
        /* The story's last result, still held by its entry until this capture replaces it; after a
         * stopped one, whose pending pages hold nothing to take, its last whole one. */
        const story_entry *was = entry != SIZE_MAX && q->pages != LITRYN_PUBLICATION_REUSE_OFF
                                     ? (const story_entry *)store->entries.data + entry
                                     : NULL;
        litryn_story_result *previous_result = !was ? NULL
                                               : was->whole && !covers(was->result, 0)
                                                   ? was->whole
                                                   : was->result;
        /* A continued layout reads the presentation its capture read. */
        previous_result = continuing ? continuing->continued_from : previous_result;
        const litryn_native_presentation *previous =
            previous_result ? &previous_result->native : NULL;
        litryn_native_presentation child = {0};
        if (r == LITRYN_OK)
        {
            anchoring anchors = {.graph = request.document.publishing,
                                 .story = i,
                                 .document = document.result,
                                 .authored = request.document.authored,
                                 .after = q->anchors && q->anchor_count ? q->anchors : NULL,
                                 .marks = q->marks};
            counts_check counts = {graph, i};
            const litryn_live_native_policy policy = {
                .on_layout = anchors.after || anchors.marks ? anchor_layout : NULL,
                .on_layout_user = &anchors,
                .placed = q->counts_exact ? counts_held : NULL,
                .placed_user = &counts,
                .fonts = q->fonts,
                .shaping = q->shaping,
                .hyphenation = q->hyphenation,
                .publishing = request.document.publishing,
                .story = i,
                .semantics = request.document.semantics,
                .direct_story = true,
                .reuse = q->reuse ? q->reuse[i] : NULL,
                .capture_limits = &report->capture_remaining,
                .reference_search = q->reference_search,
                .previous = previous,
                .records_allocator = made ? store->allocator : p->allocator,
                .authored_lineage = q->authored_lineage,
                .verify_pages = q->pages == LITRYN_PUBLICATION_REUSE_VERIFY,
                .exact_pages = p->stop,
                .exact_sources = q->exact_sources,
                .exact_source_count = q->exact_source_count,
                .sources_read_later = i + 1 < graph->story_count,
                .painted_pages = q->painted_pages,
                .paragraph_edits_full = q->paragraph_edits_full,
                .continuation = continuing ? continuing->native.continuation : NULL,
                /* Only where it reads a whole capture or none (a stopped one: none is whole). */
                .keep_continuation = made && (!previous_result || covers(previous_result, 0))};
            r = litryn_native_presentation_capture(
                child_allocator, document.result, request.document.source, q->syntax,
                request.document.authored, q->publication, &policy, report->projection_remaining,
                &child, &report->native);
        }
        capture_input input = {0};
        if (r == LITRYN_OK)
        {
            litryn_text_itemization_view items;
            r = litryn_text_itemization_get(
                litryn_content_realization_items(litryn_document_realization(document.result)),
                &items);
            input = (capture_input){items.paragraph_count, items.item_count, items.mapping_count,
                                    items.utf8_length};
            if (r == LITRYN_OK)
            {
                const size_t first = p->fields.length;
                r = place_fields(&p->story_reads, q->document.document.authored, &items, &child, i,
                                 &p->fields);
                if (r == LITRYN_OK && made && p->fields.length > first)
                {
                    r = litryn_vector_init(&made->fields, child_allocator, sizeof(page_field),
                                           _Alignof(page_field));
                    const litryn_vector story_fields = {.data =
                                                            (page_field *)p->fields.data + first,
                                                        .length = p->fields.length - first};
                    if (r == LITRYN_OK)
                    {
                        r = fields_add(&made->fields, &story_fields, i, &made->page_names);
                    }
                }
            }
        }
        if (r == LITRYN_OK && made && request.text.locate)
        {
            r = litryn_text_chunk_set_create(
                store->allocator,
                litryn_content_realization_items(litryn_document_realization(document.result)),
                &made->chunks);
            made->lineage = q->authored_lineage;
        }
        if (r == LITRYN_OK)
        {
            r = capture_debit(&report->capture_remaining, &report->projection_remaining, &input,
                              &child, &report->native);
        }
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_vector_destroy(&key);
        if (r == LITRYN_OK)
        {
            r = report_add(&report->total, &report->native);
        }
        /* A story its sources stopped later raises the stop of every story after it. */
        litryn_text_display_view stopped;
        if (r == LITRYN_OK && p->stop && child.frame &&
            litryn_text_display_get(litryn_render_frame_display(child.frame), &stopped) ==
                LITRYN_OK &&
            stopped.sources_exact > p->stop)
        {
            p->stop = stopped.sources_exact;
        }
        if (r == LITRYN_OK)
        {
            publication_child owned = {.declaration = graph->stories[i].declaration};
            r = litryn_held_text_copy(&p->names, graph->stories[i].id, &owned.id);
            if (r == LITRYN_OK && made)
            {
                made->native = child;
                if (child.continuation && previous_result)
                {
                    made->continued_from = previous_result;
                    ++previous_result->references;
                }
                /* A story kept evaluated whole: it holds no diagnostic, and none of the
                 * report's text, which the report alone owns. */
                made->document = report->document;
                made->document.text = (litryn_held_text){0};
                made->document.diagnostic = NULL;
                made->document.runtime.diagnostic_length = 0;
                made->report = report->native;
                made->input = input;
                owned.shared = made;
            }
            else if (r == LITRYN_OK)
            {
                owned.native = child;
            }
            r = r == LITRYN_OK ? litryn_vector_append(&p->children, &owned, 1) : r;
        }
        if (r != LITRYN_OK)
        {
            litryn_native_presentation_destroy(&child);
            if (made)
            {
                made->native = (litryn_native_presentation){0};
                made->charged = p;
                story_result_release(made);
            }
            return r;
        }
        publication_child *last = (publication_child *)p->children.data + i;
        last->current = made ? &made->native : &last->native;
        owners[i] = last->current;
        if (made)
        {
            /* The charge stays on this publication's books; the bytes now outlive it. A result
             * that read page values the first pass assumed is kept beside the story's settled
             * one, as is one composed beside the first pass's wraps (none) while objects with a
             * wrap settle; a story that reads none of either needs no assumed result. */
            made->charged = NULL;
            const bool assumed = (!p->pages.placed && made->reads.length) || q->wraps_provisional;
            size_t slot = assumed ? alternate : entry;
            if (!made->reads.length && alternate != SIZE_MAX && !q->wraps_settling)
            {
                store_drop(store, alternate);
            }
            /* The continued result: kept while this one is stopped and continued it, replaced by
             * this one when its own capture keeps a continuation, else dropped. */
            story_entry *at = slot != SIZE_MAX ? (story_entry *)store->entries.data + slot : NULL;
            litryn_story_result *continued = at && !assumed ? continued_take(store, at) : NULL;
            const bool counted = continued && (continued == at->result || continued == at->whole);
            const bool pending = !covers(made, 0);
            const bool replaced = !assumed && pending && made->native.continuation;
            if (replaced || !pending || !report->native.layout_continued)
            {
                continued_release(store, continued, counted);
                continued = NULL;
            }
            if (replaced)
            {
                continued = made;
                ++made->references;
            }
            continuation_end(store, replaced ? NULL : made, false);
            /* A stopped result keeps the story's last whole one (story_entry.whole). */
            litryn_story_result *whole = NULL;
            if (slot != SIZE_MAX && !assumed && !covers(made, 0))
            {
                story_entry *e = (story_entry *)store->entries.data + slot;
                if (e->whole)
                {
                    whole = e->whole;
                    e->whole = NULL;
                }
                else if (e->result && covers(e->result, 0))
                {
                    whole = e->result;
                    e->result = NULL;
                }
            }
            if (slot != SIZE_MAX)
            {
                store_drop(store, slot);
            }
            else
            {
                const story_entry *entries = store->entries.data;
                for (slot = 0; slot < store->entries.length && entries[slot].result; ++slot)
                {
                }
                /* A store that cannot grow only retains less. */
                const story_entry empty = {0};
                if (slot == store->entries.length &&
                    litryn_vector_append(&store->entries, &empty, 1) != LITRYN_OK)
                {
                    slot = SIZE_MAX;
                }
            }
            const size_t id_bytes = strlen(graph->stories[i].id) + 1;
            /* Kept beside the entry's results: the continued one when not this one, and the one
             * whose presentation its continuation reads when it is neither. */
            const litryn_story_result *from = continued ? continued->continued_from : NULL;
            const size_t apart =
                (continued && continued != made ? continued->bytes : 0) +
                (from && from != made && from != continued && from != whole ? from->bytes : 0);
            if (slot != SIZE_MAX && apart <= store->limit - store->retained_bytes &&
                made->bytes <= store->limit - store->retained_bytes - apart &&
                (made->id ||
                 litryn_allocate(store->allocator, id_bytes, 1, (void **)&made->id) == LITRYN_OK))
            {
                if (!made->id_bytes)
                {
                    memcpy(made->id, graph->stories[i].id, id_bytes);
                    made->id_bytes = id_bytes;
                }
                ++made->references;
                story_entry *e = (story_entry *)store->entries.data + slot;
                e->result = made;
                e->whole = whole;
                whole = NULL;
                e->assumed = assumed;
                store->retained_bytes += made->bytes;
                e->continued = continued;
                e->continued_bytes = continued ? apart : 0;
                e->held = continued != NULL;
                continued = NULL;
                store->retained_bytes += e->continued_bytes;
            }
            if (whole)
            {
                store->retained_bytes -= whole->bytes;
                story_result_release(whole);
            }
            continued_release(store, continued, false);
        }
        ++report->completed;
        ++report->stories_captured;
    }
    /* Completed children do not make the aggregate publication ready. Resource,
     * geometry and inspection assembly failures belong to this scene stage. */
    report->native.phase = LITRYN_NATIVE_INSPECTION;
    /* An effect paint refuses (its pixels once text is set, content only paint sees) is located
     * at its option, as layout's refusals are. */
    litryn_native_scene_refusal refusal = {0};
    litryn_native_scene_effects effects = q->effects;
    effects.refusal = &refusal;
    effects.fonts = q->fonts;
    const litryn_result made = litryn_native_scene_create_retained(
        p->allocator, q->document.document.source, q->document.document.authored,
        q->document.document.publishing, q->publication, owners, retained, graph->story_count,
        q->resources, q->resource_count, q->scene, &effects, &p->scene);
    if (made != LITRYN_OK && refusal.hint != LITRYN_PUBLISHING_HINT_NONE)
    {
        report->native.hint = refusal.hint;
        report->native.origin = refusal.origin;
        report->native.has_origin = refusal.origin.length != 0;
    }
    TRY(made);
    /* The scene's index, built from every story's cells, answers queries from here on; a story
     * keeps only its descriptors, which stop lookups and the next scene read. */
    for (size_t i = 0; i < graph->story_count && !litryn_native_scene_borrowed(p->scene); ++i)
    {
        if (owners[i])
        {
            litryn_native_edit_release_queries(owners[i]->interaction.geometry);
        }
    }

    if (q->document.document.semantics)
    {
        litryn_native_scene_evaluated_issues(p->scene,
                                             q->document.document.semantics->issues.length);
    }
    return LITRYN_OK;
}

litryn_document_semantics *litryn_native_publication_semantics_shared(litryn_native_publication *p)
{
    return p ? p->semantics : NULL;
}

const litryn_semantic_index *litryn_native_publication_semantics(const litryn_native_publication *p)
{
    return p ? litryn_document_semantics_index(p->semantics) : NULL;
}

/* One table row: its key and its page label, each held whole in `names`. */
static litryn_result table_set(litryn_vector *out, litryn_held_text *names, const char *key,
                               const char *page)
{
    litryn_semantic_page set = {0};
    TRY(litryn_held_text_copy(names, key, &set.label));
    TRY(litryn_held_text_copy(names, page, &set.page));
    return litryn_vector_append(out, &set, 1);
}

void litryn_native_publication_text_places(const litryn_native_publication *p,
                                           const litryn_publishing_text_place **items,
                                           size_t *count)
{
    litryn_native_scene_text_places(p ? p->scene : NULL, items, count);
}

void litryn_native_publication_anchor_wraps(const litryn_native_publication *p,
                                            const litryn_publishing_anchor_wrap **items,
                                            size_t *count)
{
    litryn_native_scene_anchor_wraps(p ? p->scene : NULL, items, count);
}

bool litryn_native_publication_text_places_held(const litryn_native_publication *p,
                                                const litryn_publishing_view *graph)
{
    const litryn_publishing_text_place *items = NULL;
    size_t count = 0;
    litryn_native_publication_text_places(p, &items, &count);
    return count == graph->place_count &&
           litryn_publishing_text_places_equal(items, graph->places, count);
}

void litryn_native_publication_page_reads(const litryn_native_publication *p,
                                          const litryn_semantic_page **items, size_t *count)
{
    *items = p ? p->page_reads.data : NULL;
    *count = p ? p->page_reads.length : 0;
}

litryn_result litryn_native_publication_stand_ins(const litryn_native_publication *p,
                                                  litryn_vector *out)
{
    const publication_child *children = p ? p->children.data : NULL;
    for (size_t i = 0; p && i < p->children.length; ++i)
    {
        const litryn_vector *stood = children[i].current ? &children[i].current->stand_ins : NULL;
        const size_t first = out->length;
        if (stood && stood->length)
        {
            const litryn_result r = litryn_vector_append(out, stood->data, stood->length);
            if (r != LITRYN_OK)
            {
                return r;
            }
        }
        /* A retained story's, where its source has moved to. */
        litryn_publishing_problem *added = (litryn_publishing_problem *)out->data + first;
        for (size_t k = 0; children[i].shift && k < out->length - first; ++k)
        {
            added[k].origin.start = (size_t)((litryn_i64)added[k].origin.start + children[i].shift);
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_native_publication_page_table(const litryn_native_publication *p,
                                                   const litryn_publishing *publishing,
                                                   const litryn_publishing_view *graph,
                                                   const litryn_semantic_index *index,
                                                   litryn_vector *out, litryn_held_text *names)
{
    if (!p || !graph || !out || !names)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out->length = 0;
    const publication_child *children = p->children.data;
    const size_t stories = graph->source_story_count < p->children.length
                               ? graph->source_story_count
                               : p->children.length;
    for (size_t i = 0; i < stories; ++i)
    {
        const litryn_native_presentation *owner = children[i].current;
        if (!owner || !owner->frame)
        {
            continue;
        }
        litryn_text_display_view display;
        TRY(litryn_text_display_get(litryn_render_frame_display(owner->frame), &display));
        const litryn_native_label *labels = owner->labels.data;
        for (size_t k = 0; k < owner->labels.length; ++k)
        {
            const size_t line = labels[k].line;
            if (!display.line_frames || line >= display.line_count ||
                display.line_frames[line] >= graph->frame_count)
            {
                continue; /* Overset: set on no page. */
            }
            const size_t page = graph->frames[display.line_frames[line]].page;
            const litryn_semantic_page *seen = out->data;
            bool known = page >= graph->page_count;
            for (size_t j = 0; j < out->length && !known; ++j)
            {
                known = !strcmp(seen[j].label, labels[k].label);
            }
            if (known)
            {
                continue;
            }
            TRY(table_set(out, names, labels[k].label, graph->pages[page].label));
        }
    }
    /* Every placed heading's, table's and figure's page, by its entry in the index its text read
     * (`#e<entry>`): what contents page numbers read. */
    const litryn_semantic_entry *entries = index ? index->entries.data : NULL;
    for (size_t e = 0, first = 0; entries && e < index->entries.length; ++e)
    {
        if (!e || entries[e - 1].story != entries[e].story)
        {
            first = e;
        }
        const size_t story = entries[e].story;
        const bool table = entries[e].kind == LITRYN_SEMANTIC_TABLE;
        const bool figure = entries[e].kind == LITRYN_SEMANTIC_FIGURE;
        if ((entries[e].kind != LITRYN_SEMANTIC_HEADING && !table && !figure) || story >= stories ||
            !children[story].current || !children[story].current->frame)
        {
            continue;
        }
        const litryn_native_presentation *owner = children[story].current;
        const litryn_vector *placed = table    ? &owner->placed_tables
                                      : figure ? &owner->placed_figures
                                               : &owner->headings;
        const litryn_native_heading *headings = placed->data;
        size_t at = 0;
        while (at < placed->length && headings[at].rank != e - first)
        {
            ++at;
        }
        if (at == placed->length || headings[at].line == SIZE_MAX)
        {
            continue;
        }
        litryn_text_display_view display;
        TRY(litryn_text_display_get(litryn_render_frame_display(owner->frame), &display));
        const size_t line = headings[at].line;
        if (!display.line_frames || line >= display.line_count ||
            display.line_frames[line] >= graph->frame_count)
        {
            continue;
        }
        const size_t page = graph->frames[display.line_frames[line]].page;
        if (page < graph->page_count)
        {
            char key[sizeof(LITRYN_SEMANTIC_PAGE_ENTRY) + 20];
            snprintf(key, sizeof(key), LITRYN_SEMANTIC_PAGE_ENTRY, e);
            TRY(table_set(out, names, key, graph->pages[page].label));
        }
    }
    /* Each page, frame, story and paginate a reference read (LANGUAGE §12): a page's own
     * label, a frame's page's, and the page of a story's first placed line. */
    const litryn_semantic_page *reads = p->page_reads.data;
    for (size_t k = 0; publishing && k < p->page_reads.length; ++k)
    {
        const char *id = reads[k].label;
        const litryn_semantic_page *seen = out->data;
        bool known = id[0] == '#' || id[0] == '@';
        for (size_t j = 0; j < out->length && !known; ++j)
        {
            known = !strcmp(seen[j].label, id);
        }
        size_t row = 0;
        const litryn_publishing_element kind =
            known ? LITRYN_PUBLISHING_ELEMENT_NONE
                  : litryn_publishing_element_find(publishing, id, &row);
        size_t page = SIZE_MAX;
        if (kind == LITRYN_PUBLISHING_ELEMENT_PAGE)
        {
            page = row;
        }
        else if (kind == LITRYN_PUBLISHING_ELEMENT_FRAME && row < graph->frame_count)
        {
            page = graph->frames[row].page;
        }
        else if (kind == LITRYN_PUBLISHING_ELEMENT_STORY && row < stories &&
                 children[row].current && children[row].current->frame)
        {
            litryn_text_display_view display;
            TRY(litryn_text_display_get(litryn_render_frame_display(children[row].current->frame),
                                        &display));
            if (display.line_frames && display.line_count &&
                display.line_frames[0] < graph->frame_count)
            {
                page = graph->frames[display.line_frames[0]].page;
            }
        }
        if (page < graph->page_count)
        {
            TRY(table_set(out, names, id, graph->pages[page].label));
        }
    }
    /* Each page field's own page, and the last page's label. */
    const page_field *fields = p->fields.data;
    for (size_t k = 0; k < p->fields.length; ++k)
    {
        const litryn_native_presentation *owner =
            fields[k].story < p->children.length ? children[fields[k].story].current : NULL;
        if (!owner || !owner->frame)
        {
            continue;
        }
        litryn_text_display_view display;
        TRY(litryn_text_display_get(litryn_render_frame_display(owner->frame), &display));
        if (!display.line_frames || fields[k].line >= display.line_count ||
            display.line_frames[fields[k].line] >= graph->frame_count)
        {
            continue;
        }
        const size_t page = graph->frames[display.line_frames[fields[k].line]].page;
        if (page < graph->page_count)
        {
            TRY(table_set(out, names, fields[k].key, graph->pages[page].label));
        }
    }
    if (graph->page_count)
    {
        TRY(table_set(out, names, LITRYN_SEMANTIC_PAGE_COUNT,
                      graph->pages[graph->page_count - 1].label));
    }
    return LITRYN_OK;
}

bool litryn_native_publication_story_retained(const litryn_native_publication *p, size_t story)
{
    return p && story < p->children.length &&
           ((const publication_child *)p->children.data)[story].retained;
}

litryn_result litryn_native_publication_story_current(litryn_native_publication *p,
                                                      const litryn_publishing *publishing,
                                                      size_t story)
{
    if (!p || !publishing || story >= p->children.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    publication_child *c = (publication_child *)p->children.data + story;
    if (!c->retained)
    {
        return LITRYN_OK;
    }
    const litryn_native_publication_request *q = &p->request;
    litryn_document_request request = q->document;
    request.document.publishing = publishing;
    request.document.story = story;
    request.text.chunks = p->caller; /* As for each story's evaluation. */
    litryn_document_report document = {0};
    litryn_result r = litryn_document_evaluate(p->allocator, &request, &document);
    if (r == LITRYN_OK)
    {
        r = litryn_native_document_refusal(&document);
    }
    litryn_native_presentation child = {0};
    if (r == LITRYN_OK)
    {
        litryn_native_report native = {0};
        const litryn_live_native_policy policy = {.fonts = q->fonts,
                                                  .shaping = q->shaping,
                                                  .hyphenation = q->hyphenation,
                                                  .publishing = request.document.publishing,
                                                  .story = story,
                                                  .semantics = request.document.semantics,
                                                  .direct_story = true,
                                                  .reuse = q->reuse ? q->reuse[story] : NULL,
                                                  .capture_limits = &q->capture};
        r = litryn_native_presentation_capture(
            p->allocator, document.result, request.document.source, q->syntax,
            request.document.authored, q->publication, &policy, q->projection, &child, &native);
    }
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    if (r == LITRYN_OK)
    {
        /* The scene proves this is the display it already painted, before it reads it. */
        c->native = child;
        child = (litryn_native_presentation){0};
        r = litryn_native_scene_replace_child(p->scene, request.document.source,
                                              request.document.authored,
                                              request.document.publishing, story, &c->native);
    }
    if (r != LITRYN_OK)
    {
        litryn_native_presentation_destroy(&child);
        litryn_native_presentation_destroy(&c->native);
        return r == LITRYN_ERROR_OUT_OF_MEMORY && p->limited ? LITRYN_ERROR_LIMIT : r;
    }
    c->current = &c->native;
    c->retained = false;
    c->shift = 0;
    return LITRYN_OK;
}

bool litryn_native_publication_story_holds(const litryn_native_publication *p, size_t story,
                                           size_t position)
{
    if (!p || story >= p->children.length)
    {
        return false;
    }
    const publication_child *c = (const publication_child *)p->children.data + story;
    return c->declaration.source_entry == 0 && position >= c->declaration.start &&
           position - c->declaration.start <= c->declaration.length;
}

litryn_i64 litryn_native_publication_story_shift(const litryn_native_publication *p, size_t story)
{
    return p && story < p->children.length
               ? ((const publication_child *)p->children.data)[story].shift
               : 0;
}

/* Occurrence of flow `sequence` holding `frame`, zero when it is another frame. */
static unsigned frame_occurrence(const litryn_publishing_view *graph, size_t frame, size_t sequence)
{
    if (frame >= graph->frame_count || !graph->frames[frame].generated ||
        graph->frames[frame].sequence != sequence)
    {
        return 0;
    }
    return graph->frames[frame].occurrence;
}

/* Whether the story's placed lines leave its flows' counts exact: litryn_native_publication_flow_
 * exact's test of each flow the story owns, which fails whenever this does. */
static bool counts_held(void *user, const litryn_text_layout_report *layout)
{
    const counts_check *c = user;
    for (size_t t = 0; t < c->graph->sequence_count; ++t)
    {
        const litryn_publishing_sequence *sequence = &c->graph->sequences[t];
        if (sequence->story != c->story)
        {
            continue;
        }
        const unsigned used = frame_occurrence(c->graph, layout->last_frame, t);
        const unsigned floor = sequence->minimum;
        if (layout->overset || (used > floor ? used : floor) != sequence->occurrences)
        {
            return false;
        }
    }
    return true;
}

/* Where a line's text stands in its text's order: a collected endnote's body where its \\endnotes
 * is written, any other text at its own source start. */
static litryn_result anchor_start(const litryn_text_itemization_view *text,
                                  const litryn_authored_result *authored, size_t context,
                                  size_t *start)
{
    for (size_t at = context; at != LITRYN_TYPOGRAPHY_NONE;)
    {
        const litryn_typography_context *c = litryn_typography_context_at(text->typography, at);
        if (!c || (c->parent != LITRYN_TYPOGRAPHY_NONE && c->parent >= at))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_LIST &&
            c->identity.domain == LITRYN_FLOW_AUTHORED && litryn_authored_handle_is_valid(c->owner))
        {
            litryn_authored_construct_info construct;
            if (litryn_authored_result_construct(authored, c->owner, &construct) == LITRYN_OK &&
                construct.core_form == LITRYN_AUTHORED_CORE_ENDNOTES)
            {
                litryn_authored_node_info info;
                TRY(litryn_authored_result_node(authored, c->owner, &info));
                for (size_t i = 0; i < info.origin_count; ++i)
                {
                    litryn_authored_origin origin;
                    TRY(litryn_authored_result_origin(authored, c->owner, i, &origin));
                    if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
                    {
                        *start = origin.start;
                        return LITRYN_OK;
                    }
                }
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        at = c->parent;
    }
    return LITRYN_OK;
}

/* Where each page written inside flow `sequence`'s text stands (LANGUAGE §4 rule 3): after the
 * occurrence holding the last line set before it in source order, or the first when none is.
 * `after` has one place per written page of the graph, in source order. */
static litryn_result flow_anchors(const litryn_publishing *graph, size_t sequence,
                                  const litryn_document_result *document,
                                  const litryn_authored_result *authored,
                                  const litryn_text_display *display, unsigned *after)
{
    litryn_publishing_view view;
    TRY(litryn_publishing_get(graph, &view));
    litryn_text_display_view d;
    TRY(litryn_text_display_get(display, &d));
    litryn_text_itemization_view text;
    TRY(litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &text));
    for (size_t at = 0; at < view.page_count; ++at)
    {
        if (!view.pages[at].inserted)
        {
            continue;
        }
        /* Its place among the written pages, in source order: how many begin before it. */
        size_t mine = 0;
        for (size_t other = 0; other < view.page_count; ++other)
        {
            mine += view.pages[other].inserted && view.pages[other].anchor < view.pages[at].anchor;
        }
        if (view.pages[at].inserted != sequence + 1)
        {
            continue;
        }
        unsigned placed = 1;
        for (size_t i = 0; i < d.line_count; ++i)
        {
            const size_t paint = d.source_lines ? d.source_lines[i] : i;
            const size_t paragraph = d.lines[paint].paragraph;
            if (paragraph >= text.paragraph_count)
            {
                continue;
            }
            /* Where this line's text begins in source: the origin of the first authored mapping
             * reaching its logical start. A page call always ends a text fragment, so a mapping
             * lies wholly before or after the page. A generated number or marker has no source
             * position. */
            const litryn_text_paragraph *record = &text.paragraphs[paragraph];
            const size_t from = d.lines[paint].logical_start;
            size_t start = SIZE_MAX;
            for (size_t m = 0; m < record->mapping_count && start == SIZE_MAX; ++m)
            {
                const litryn_text_mapping mapping =
                    litryn_text_mapping_get(&text, record->first_mapping + m);
                if (mapping.owner.domain == LITRYN_FLOW_AUTHORED && !mapping.origin.source_entry &&
                    (mapping.logical_start + mapping.logical_length > from ||
                     m + 1 == record->mapping_count))
                {
                    start = mapping.origin.start;
                    TRY(anchor_start(&text, authored, mapping.context, &start));
                }
            }
            if (start == SIZE_MAX)
            {
                continue;
            }
            const unsigned occurrence =
                d.line_frames ? frame_occurrence(&view, d.line_frames[paint], sequence) : 0;
            if (start < view.pages[at].anchor && occurrence)
            {
                placed = occurrence;
            }
        }
        after[mine] = placed;
    }
    return LITRYN_OK;
}

void litryn_native_page_marks_release(litryn_native_page_marks *m)
{
    if (m && m->marks)
    {
        litryn_deallocate(m->allocator, m->marks, m->capacity * sizeof(*m->marks),
                          _Alignof(litryn_publishing_page_mark));
    }
    if (m)
    {
        *m = (litryn_native_page_marks){.allocator = m->allocator};
    }
}

/* Room for `count` marks, from the marks' allocator; on failure nothing changes. */
static litryn_result marks_reserve(litryn_native_page_marks *m, size_t count)
{
    if (count <= m->capacity)
    {
        return LITRYN_OK;
    }
    if (count > SIZE_MAX / 2 / sizeof(*m->marks))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t capacity = count < 8 ? 8 : count * 2;
    litryn_publishing_page_mark *grown = NULL;
    TRY(litryn_allocate(m->allocator, capacity * sizeof(*grown),
                        _Alignof(litryn_publishing_page_mark), (void **)&grown));
    if (m->count)
    {
        memcpy(grown, m->marks, m->count * sizeof(*grown));
    }
    if (m->marks)
    {
        litryn_deallocate(m->allocator, m->marks, m->capacity * sizeof(*m->marks),
                          _Alignof(litryn_publishing_page_mark));
    }
    m->marks = grown;
    m->capacity = capacity;
    return LITRYN_OK;
}

litryn_result litryn_native_page_marks_set(litryn_native_page_marks *into, litryn_allocator a,
                                           const litryn_publishing_page_mark *marks, size_t count)
{
    if (!into || (count && !marks) || !litryn_allocator_is_valid(into->marks ? into->allocator : a))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!into->marks)
    {
        into->allocator = a;
    }
    TRY(marks_reserve(into, count));
    if (count)
    {
        memcpy(into->marks, marks, count * sizeof(*marks));
    }
    into->count = count;
    return LITRYN_OK;
}

bool litryn_native_page_marks_equal(const litryn_publishing_page_mark *a, size_t a_count,
                                    const litryn_publishing_page_mark *b, size_t b_count)
{
    if (a_count != b_count)
    {
        return false;
    }
    for (size_t i = 0; i < a_count; ++i)
    {
        if (a[i].sequence != b[i].sequence || a[i].occurrence != b[i].occurrence ||
            a[i].kind != b[i].kind)
        {
            return false;
        }
    }
    return true;
}

/* What breaks made of flow `sequence`'s occurrences in this layout (LANGUAGE §7): the one
 * holding the first line of a paragraph that breaks before a page (`page`, `left` or `right`) is
 * opened; one holding no line just before the page a side break opened is the blank page that
 * break inserted. They replace the flow's marks in `into`. */
static litryn_result flow_marks(const litryn_publishing_view *view, size_t sequence,
                                const litryn_text_display *display, const unsigned char *breaks,
                                size_t break_count, litryn_native_page_marks *into)
{
    litryn_text_display_view d;
    TRY(litryn_text_display_get(display, &d));
    const unsigned occurrences = view->sequences[sequence].occurrences;
    /* Per occurrence: bit 0 a line, bit 1 opened, bit 2 blank. Per paragraph: its first line
     * seen. Sized to them (DEVELOPMENT "No artificial limits"). */
    const size_t bytes = (size_t)occurrences + 1 + break_count;
    unsigned char *flags = NULL;
    const litryn_allocator a = into->allocator;
    TRY(litryn_allocate(a, bytes, 1, (void **)&flags));
    memset(flags, 0, bytes);
    unsigned char *seen = flags + occurrences + 1;
    for (size_t i = 0; i < d.line_count; ++i)
    {
        const size_t paint = d.source_lines ? d.source_lines[i] : i;
        const unsigned at =
            d.line_frames ? frame_occurrence(view, d.line_frames[paint], sequence) : 0;
        if (!at || at > occurrences)
        {
            continue;
        }
        flags[at] |= 1u;
        const size_t paragraph = d.lines[paint].paragraph;
        if (paragraph < break_count && !seen[paragraph])
        {
            seen[paragraph] = 1;
            flags[at] |= breaks[paragraph] >= 3 ? 2u : 0u;
            /* The side break left the page before empty: that page is its blank. */
            if (breaks[paragraph] >= 4 && at > 1)
            {
                seen[paragraph] = 2;
            }
        }
    }
    for (size_t i = 0; i < d.line_count; ++i)
    {
        const size_t paint = d.source_lines ? d.source_lines[i] : i;
        const size_t paragraph = d.lines[paint].paragraph;
        if (paragraph >= break_count || seen[paragraph] != 2)
        {
            continue;
        }
        seen[paragraph] = 1;
        const unsigned at = frame_occurrence(view, d.line_frames[paint], sequence);
        if (!(flags[at - 1] & 1u))
        {
            flags[at - 1] |= 4u;
        }
    }
    /* The flow's marks are one run in the ordered list: replace it. */
    size_t from = 0;
    while (from < into->count && into->marks[from].sequence < sequence)
    {
        ++from;
    }
    size_t to = from;
    while (to < into->count && into->marks[to].sequence == sequence)
    {
        ++to;
    }
    size_t made = 0;
    for (unsigned k = 1; k <= occurrences; ++k)
    {
        made += (flags[k] & 6u) != 0;
    }
    litryn_result r = LITRYN_OK;
    if (made > to - from)
    {
        r = marks_reserve(into, into->count - (to - from) + made);
    }
    if (r == LITRYN_OK)
    {
        if (to < into->count) /* An empty list may have no storage yet. */
        {
            memmove(into->marks + from + made, into->marks + to,
                    (into->count - to) * sizeof(*into->marks));
        }
        into->count = into->count - (to - from) + made;
        size_t at = from;
        for (unsigned k = 1; k <= occurrences; ++k)
        {
            if (flags[k] & 6u)
            {
                into->marks[at++] = (litryn_publishing_page_mark){
                    .sequence = (unsigned)sequence,
                    .occurrence = k,
                    .kind = (flags[k] & 4u) ? LITRYN_PUBLISHING_PAGE_BLANK
                                            : LITRYN_PUBLISHING_PAGE_OPENED};
            }
        }
    }
    litryn_deallocate(a, flags, bytes, 1);
    return r;
}

/* The layout of a sizing pass, before it is released: the written pages of the flows its story
 * continues, and what breaks made of their occurrences. */
static litryn_result anchor_layout(void *user, const litryn_text_display *display,
                                   const unsigned char *breaks, size_t break_count)
{
    const anchoring *k = user;
    litryn_publishing_view view;
    TRY(litryn_publishing_get(k->graph, &view));
    for (size_t t = 0; t < view.sequence_count; ++t)
    {
        if (view.sequences[t].story != k->story)
        {
            continue;
        }
        if (k->after)
        {
            TRY(flow_anchors(k->graph, t, k->document, k->authored, display, k->after));
        }
        if (k->marks)
        {
            TRY(flow_marks(&view, t, display, breaks, break_count, k->marks));
        }
    }
    return LITRYN_OK;
}

static litryn_result capacity_pass(litryn_allocator a, const litryn_native_publication_request *q,
                                   const litryn_publishing *graph, size_t story,
                                   litryn_text_layout_report *out, litryn_native_flow_report *flow)
{
    litryn_publishing_view view;
    TRY(litryn_publishing_get(graph, &view));
    litryn_document_request request = q->document;
    request.document.publishing = graph;
    request.document.story = story;
    /* The story's last kept paragraphs, so that a paragraph is the same chunk here as in the
     * story's evaluation (its shaping is then kept across passes and edits). Nothing is recorded
     * for a later evaluation: the store keeps the story evaluation's chunks. */
    const litryn_story_store *store = q->stories;
    if (store && q->pages != LITRYN_PUBLICATION_REUSE_OFF && story < view.story_count)
    {
        const story_entry *entries = store->entries.data;
        const litryn_story_result *last = NULL;
        for (size_t k = 0; k < store->entries.length && !last; ++k)
        {
            if (entries[k].result && !entries[k].assumed &&
                !strcmp(entries[k].result->id, view.stories[story].id))
            {
                last = entries[k].result;
            }
        }
        if (last && last->lineage == q->authored_lineage && last->chunks)
        {
            /* Only to take from: locating Texts to record chunks for later is the story's
             * evaluation's work. */
            request.text =
                (litryn_text_reuse){.previous = last->chunks,
                                    .locate = locate_text,
                                    .locate_user = (void *)(uintptr_t)request.document.authored,
                                    .chunks = store->allocator};
            take_local(&request, q, last);
        }
    }
    litryn_document_report document = {0};
    litryn_result r = litryn_document_evaluate(a, &request, &document);
    if (r == LITRYN_OK && document.outcome != LITRYN_DOCUMENT_EVALUATED)
    {
        r = litryn_native_document_refusal(&document);
        flow->evaluation_refused = true;
        litryn_document_report_release(&flow->document);
        flow->document = document; /* Its text the flow report's now. */
        flow->document.result = NULL;
        document.text = (litryn_held_text){0};
    }
    if (r == LITRYN_OK && q->pages == LITRYN_PUBLICATION_REUSE_VERIFY)
    {
        r = verify_kept(a, &request, &document);
    }
    litryn_native_presentation child = {0};
    litryn_native_report native = {0};
    if (r == LITRYN_OK)
    {
        const litryn_native_capture_limits capture = q->capture;
        anchoring anchors = {.graph = graph,
                             .story = story,
                             .document = document.result,
                             .authored = request.document.authored,
                             .after = flow->after_count ? flow->after : NULL,
                             .marks = &flow->marks};
        const litryn_live_native_policy policy = {
            .fonts = q->fonts,
            .shaping = q->shaping,
            .hyphenation = q->hyphenation,
            .publishing = graph,
            .story = story,
            .direct_story = true,
            .reuse = q->reuse && story < q->reuse_count ? q->reuse[story] : NULL,
            .layout_only = true,
            .capture_limits = &capture,
            .reference_search = q->reference_search,
            .on_layout = anchor_layout,
            .on_layout_user = &anchors};
        r = litryn_native_presentation_capture(a, document.result, request.document.source,
                                               q->syntax, request.document.authored, q->publication,
                                               &policy, q->projection, &child, &native);
        if (native.layout.unavailable_policy)
        {
            flow->unavailable_policy = true;
            flow->policy_origin = document.composition.origins[LITRYN_COMPOSITION_HYPHENATION];
        }
        if (r != LITRYN_OK)
        {
            flow->layout_refused = true;
            flow->layout = native;
        }
    }
    if (r == LITRYN_OK)
    {
        *out = child.layout;
    }
    litryn_native_presentation_destroy(&child);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    return r;
}

/* Each flow's occurrence count (litryn_native_publication_flow), into report->counts, from the
 * counts it holds: each continuing story laid out into its flow's capacity, doubled while it fills
 * it and is still overset. counts is a working copy of the counts and the places of the written
 * pages after them. */
static litryn_result size_flows(litryn_allocator a, const litryn_native_publication_request *q,
                                const litryn_publishing_view *base,
                                litryn_native_flow_report *report, unsigned *counts, size_t written)
{
    const litryn_content_document_context *context = &q->document.document;
    unsigned *placed_after = counts ? counts + base->sequence_count : NULL;
    litryn_result r = LITRYN_OK;
    for (size_t t = 0; r == LITRYN_OK && report->counts && counts && t < base->sequence_count; ++t)
    {
        const size_t story = base->sequences[t].story;
        const unsigned floor = report->counts[t];
        /* Sizing places the pages written in text where the last pass found them, so that the
         * sides of the pages after them are those the final graph gives. */
        litryn_publishing_occurrences resolved = {.counts = report->counts,
                                                  .count = report->count,
                                                  .omit_furniture = true,
                                                  .after = report->after,
                                                  .after_count = report->after_count,
                                                  .marks = report->marks.marks,
                                                  .mark_count = report->marks.count,
                                                  .grown = report->grown,
                                                  .grown_count = report->grown_count,
                                                  .places = report->places,
                                                  .place_count = report->place_count,
                                                  .anchor_wraps = base->anchor_wraps,
                                                  .anchor_wrap_count = base->anchor_wrap_count};
        litryn_publishing_report sizing = {0};
        /* The capacity is known from the counts while the pages stay far from the page numbers'
         * end: a graph has at most two pages for each page it declares (the page, and the blank
         * before a spread's first) and one for each occurrence, so the graph at these counts has
         * at most `bound` pages. Only nearer the end is it built to count them. */
        size_t bound = base->page_count <= SIZE_MAX / 2 ? 2 * base->page_count : SIZE_MAX;
        for (size_t k = 0; k < base->sequence_count; ++k)
        {
            bound = bound <= SIZE_MAX - report->counts[k] ? bound + report->counts[k] : SIZE_MAX;
        }
        unsigned capacity = litryn_publishing_flow_capacity(floor, bound);
        if (capacity != litryn_publishing_flow_capacity(floor, 0))
        {
            r = litryn_preview_graph_composing(a, context->source, context->source_id,
                                               context->authored, &resolved, base->libraries,
                                               !q->document.untrusted, context->pictures, &sizing);
            ++report->graphs;
            if (r == LITRYN_OK && sizing.outcome == LITRYN_PUBLISHING_READY)
            {
                litryn_publishing_view view;
                r = litryn_publishing_get(sizing.result, &view);
                capacity = litryn_publishing_sequence_capacity(&view, t);
            }
            else if (r == LITRYN_OK)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_publishing_report_destroy(&sizing);
            sizing = (litryn_publishing_report){0};
        }
        memcpy(counts, report->counts, base->sequence_count * sizeof(unsigned));
        /* Lay the flow out into its capacity; while it fills it and is still overset, double the
         * capacity and lay it out again (DEVELOPMENT "No artificial limits"). Plans from the pass
         * before are reused. A pass that places no more lines than the one before, its pages
         * notwithstanding, made no progress (a keep group that fits no fresh column top, a row
         * taller than a column): more pages would not either, and the text is overset where it
         * stopped, its pages those its placed text uses (the problem standing in, LANGUAGE
         * "Problems and their stand-ins"). */
        size_t placed_before = SIZE_MAX;
        /* Passes made again because the written pages moved, which moves the sides of the pages
         * after them (LANGUAGE §7): each settles a page's place at least, so this bounds them.
         */
        size_t settling = 0;
        for (bool grow = true; r == LITRYN_OK && grow;)
        {
            grow = false;
            counts[t] = capacity;
            resolved.counts = counts;
            resolved.marks = report->marks.marks;
            resolved.mark_count = report->marks.count;
            if (written)
            {
                memcpy(placed_after, report->after, written * sizeof(unsigned));
            }
            r = litryn_preview_graph_composing(a, context->source, context->source_id,
                                               context->authored, &resolved, base->libraries,
                                               !q->document.untrusted, context->pictures, &sizing);
            ++report->graphs;
            if (r == LITRYN_OK && sizing.outcome != LITRYN_PUBLISHING_READY)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_text_layout_report layout = {0};
            if (r == LITRYN_OK)
            {
                r = capacity_pass(a, q, sizing.result, story, &layout, report);
            }
            if (r == LITRYN_OK)
            {
                litryn_publishing_view view;
                r = litryn_publishing_get(sizing.result, &view);
                const unsigned used =
                    r == LITRYN_OK ? frame_occurrence(&view, layout.last_frame, t) : 0;
                ++report->passes;
                search_work_take(&report->search, &layout);
                const unsigned most = (unsigned)(LITRYN_PUBLISHING_PAGE_NUMBERS - view.page_count +
                                                 view.sequences[t].occurrences);
                const bool stuck = layout.placed_lines == placed_before;
                placed_before = layout.placed_lines;
                if (r == LITRYN_OK && layout.overset && used >= capacity && capacity < most &&
                    !stuck)
                {
                    /* At least double; more when the lines composed say how many pages the
                     * placed ones took, with an eighth to spare. */
                    size_t next = (size_t)capacity * 2;
                    if (layout.placed_lines && layout.selected_lines > layout.placed_lines &&
                        layout.selected_lines / layout.placed_lines < most)
                    {
                        const litryn_u64 estimate =
                            (litryn_u64)capacity * layout.selected_lines / layout.placed_lines;
                        const litryn_u64 spared = estimate + estimate / 8 + 1;
                        if (spared > next)
                        {
                            next = spared > most ? most : (size_t)spared;
                        }
                    }
                    capacity = next > most ? most : (unsigned)next;
                    grow = true;
                }
                else if (r == LITRYN_OK && written && settling <= written && view.page_count &&
                         view.pages[0].side != LITRYN_PUBLISHING_SIDE_NONE &&
                         memcmp(placed_after, report->after, written * sizeof(unsigned)))
                {
                    /* With a binding the pages after a written page take their sides from where
                     * it stands: compose again with it there. */
                    ++settling;
                    grow = true;
                }
                else
                {
                    /* Stuck, what fits no column was carried on to the last column: the pages
                     * are those the text before it uses. */
                    const unsigned kept =
                        stuck ? frame_occurrence(&view, layout.before_carried_frame, t) : used;
                    report->counts[t] = kept > floor ? kept : floor;
                    if (layout.overset && report->outcome == LITRYN_NATIVE_FLOW_READY)
                    {
                        report->outcome = used < capacity || stuck ? LITRYN_NATIVE_FLOW_UNPLACEABLE
                                                                   : LITRYN_NATIVE_FLOW_LIMIT;
                        report->failed = t;
                    }
                }
            }
            litryn_publishing_report_destroy(&sizing);
            sizing = (litryn_publishing_report){0};
        }
    }
    return r;
}

/* Whether the measured text areas differ from those a report holds. */
static bool grown_differ(const litryn_native_flow_report *report, const int64_t *measured)
{
    return report->grown_count &&
           memcmp(report->grown, measured, report->grown_count * sizeof(*measured)) != 0;
}

/* Each auto-size frame's text area (`grow`), into
 * measured[ordinal]: its story laid out on a graph at the report's counts and the areas measured
 * so far, the frame's own a provisional one its text cannot fill (no wrap reaches it), doubled
 * while its text fills it and is still overset up to LITRYN_PUBLISHING_GROW_MOST; then what its
 * text takes. Stories with no line in it take zero. */
static litryn_result size_grown(litryn_allocator a, const litryn_native_publication_request *q,
                                const litryn_publishing_view *base,
                                litryn_native_flow_report *report, int64_t *measured)
{
    const litryn_content_document_context *context = &q->document.document;
    memcpy(measured, report->grown, report->grown_count * sizeof(*measured));
    litryn_result r = LITRYN_OK;
    for (size_t f = 0; r == LITRYN_OK && f < base->source_frame_count; ++f)
    {
        const litryn_publishing_frame *frame = &base->frames[f];
        if (!frame->grow || frame->grown >= report->grown_count)
        {
            continue;
        }
        const size_t k = frame->grown;
        int64_t provisional = LITRYN_PUBLISHING_GROW_PROVISIONAL;
        size_t placed_before = SIZE_MAX;
        for (bool again = true; r == LITRYN_OK && again;)
        {
            again = false;
            measured[k] = -provisional;
            const litryn_publishing_occurrences at = {.counts = report->counts,
                                                      .count = report->count,
                                                      .omit_furniture = true,
                                                      .after = report->after,
                                                      .after_count = report->after_count,
                                                      .marks = report->marks.marks,
                                                      .mark_count = report->marks.count,
                                                      .grown = measured,
                                                      .grown_count = report->grown_count,
                                                      .places = report->places,
                                                      .place_count = report->place_count,
                                                      .anchor_wraps = base->anchor_wraps,
                                                      .anchor_wrap_count = base->anchor_wrap_count};
            litryn_publishing_report sizing = {0};
            r = litryn_publishing_build_libraries(a, context->source, context->source_id,
                                                  context->authored, &at, base->libraries, &sizing);
            if (r == LITRYN_OK && sizing.outcome != LITRYN_PUBLISHING_READY)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_text_layout_report layout = {0};
            if (r == LITRYN_OK)
            {
                r = capacity_pass(a, q, sizing.result, frame->story, &layout, report);
            }
            litryn_publishing_report_destroy(&sizing);
            if (r != LITRYN_OK)
            {
                break;
            }
            ++report->passes;
            search_work_take(&report->search, &layout);
            const bool stuck = layout.placed_lines == placed_before;
            placed_before = layout.placed_lines;
            if (layout.overset && !stuck && provisional < LITRYN_PUBLISHING_GROW_MOST)
            {
                provisional *= 2;
                again = true;
                continue;
            }
            /* Overset where no taller area helps: the final composition reports it. */
            measured[k] = layout.grown > 0 ? layout.grown : 0;
        }
    }
    return r;
}

litryn_result litryn_native_publication_flow(litryn_allocator a,
                                             const litryn_native_publication_request *q,
                                             litryn_native_flow_report *out)
{
    if (!litryn_allocator_is_valid(a) || !q || !out || !q->document.document.publishing)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_view base;
    TRY(litryn_publishing_get(q->document.document.publishing, &base));
    /* Per-flow counts sized to the flows (DEVELOPMENT "No artificial limits"): the report's, and a
     * working copy. */
    litryn_native_flow_report report = {.failed = SIZE_MAX};
    size_t written = 0;
    for (size_t at = 0; at < base.page_count; ++at)
    {
        written += base.pages[at].inserted != 0;
    }
    TRY(litryn_native_flow_report_counts(&report, a, NULL, base.sequence_count, written));
    /* No counts, no flows: each loop over the flows runs only while its counts exist. */
    for (size_t t = 0; report.counts && t < base.sequence_count; ++t)
    {
        report.counts[t] = base.sequences[t].occurrences;
    }
    /* A working copy of the counts, then where the last pass found the written pages before it
     * placed them again; and of the auto-size frames' areas. */
    unsigned *counts = NULL;
    int64_t *measured = NULL;
    const size_t working = base.sequence_count + written;
    litryn_result r = LITRYN_OK;
    if (base.sequence_count)
    {
        r = litryn_allocate(a, working * sizeof(unsigned), _Alignof(unsigned), (void **)&counts);
    }
    if (r == LITRYN_OK && base.grown_count)
    {
        r = litryn_native_flow_report_grown(&report, NULL, base.grown_count);
        r = r == LITRYN_OK ? litryn_allocate(a, base.grown_count * sizeof(int64_t),
                                             _Alignof(int64_t), (void **)&measured)
                           : r;
    }
    if (r != LITRYN_OK)
    {
        if (counts)
        {
            litryn_deallocate(a, counts, working * sizeof(unsigned), _Alignof(unsigned));
        }
        litryn_native_flow_report_release(&report);
        return r;
    }
    /* Auto-size frames first, at the minimum counts: a flow's text may meet their boxes. Their
     * text may read page numbers the flows set, so with flows they are measured again at the
     * sized counts, and the flows sized once more from the minimum counts when an area moved;
     * an area that moves again then is the production check's refusal. */
    if (base.grown_count)
    {
        r = size_grown(a, q, &base, &report, measured);
        if (r == LITRYN_OK)
        {
            memcpy(report.grown, measured, base.grown_count * sizeof(int64_t));
        }
    }
    if (r == LITRYN_OK && base.sequence_count)
    {
        r = size_flows(a, q, &base, &report, counts, written);
    }
    if (r == LITRYN_OK && base.grown_count && base.sequence_count)
    {
        r = size_grown(a, q, &base, &report, measured);
        if (r == LITRYN_OK && grown_differ(&report, measured))
        {
            memcpy(report.grown, measured, base.grown_count * sizeof(int64_t));
            for (size_t t = 0; report.counts && t < base.sequence_count; ++t)
            {
                report.counts[t] = base.sequences[t].occurrences;
            }
            r = size_flows(a, q, &base, &report, counts, written);
        }
    }
    if (counts)
    {
        litryn_deallocate(a, counts, working * sizeof(unsigned), _Alignof(unsigned));
    }
    if (measured)
    {
        litryn_deallocate(a, measured, base.grown_count * sizeof(int64_t), _Alignof(int64_t));
    }
    if (r == LITRYN_OK || report.unavailable_policy || report.evaluation_refused)
    {
        *out = report; /* The caller now owns its counts. */
        return r;
    }
    if (report.layout_refused)
    {
        out->layout_refused = true;
        out->layout = report.layout;
    }
    litryn_native_flow_report_release(&report);
    return r;
}

litryn_result litryn_native_flow_report_places(litryn_native_flow_report *report,
                                               litryn_allocator a,
                                               const litryn_publishing_text_place *places,
                                               size_t count)
{
    if (!report || !litryn_allocator_is_valid(a) || (count && !places) ||
        count > SIZE_MAX / sizeof(*places))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_text_place *copy = NULL;
    if (count)
    {
        TRY(litryn_allocate(a, count * sizeof(*copy), _Alignof(litryn_publishing_text_place),
                            (void **)&copy));
        memcpy(copy, places, count * sizeof(*copy));
    }
    if (report->places)
    {
        litryn_deallocate(report->places_allocator, report->places,
                          report->place_count * sizeof(*report->places),
                          _Alignof(litryn_publishing_text_place));
    }
    report->places = copy;
    report->place_count = count;
    report->places_allocator = a;
    return LITRYN_OK;
}

litryn_result litryn_native_flow_report_anchor_wraps(litryn_native_flow_report *report,
                                                     litryn_allocator a,
                                                     const litryn_publishing_anchor_wrap *items,
                                                     size_t count)
{
    if (!report || !litryn_allocator_is_valid(a) || (count && !items) ||
        count > SIZE_MAX / sizeof(*items) ||
        (report->places && report->places_allocator.allocate != a.allocate))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_anchor_wrap *copy = NULL;
    if (count)
    {
        TRY(litryn_allocate(a, count * sizeof(*copy), _Alignof(litryn_publishing_anchor_wrap),
                            (void **)&copy));
        memcpy(copy, items, count * sizeof(*copy));
    }
    if (report->anchor_wraps)
    {
        litryn_deallocate(report->places_allocator, report->anchor_wraps,
                          report->anchor_wrap_count * sizeof(*report->anchor_wraps),
                          _Alignof(litryn_publishing_anchor_wrap));
    }
    report->anchor_wraps = copy;
    report->anchor_wrap_count = count;
    report->places_allocator = a;
    return LITRYN_OK;
}

void litryn_native_publication_report_release(litryn_native_publication_report *report)
{
    if (report)
    {
        litryn_document_report_release(&report->document);
    }
}

void litryn_native_flow_report_release(litryn_native_flow_report *report)
{
    if (report)
    {
        litryn_native_page_marks_release(&report->marks);
        litryn_document_report_release(&report->document);
    }
    if (report && report->anchor_wraps)
    {
        litryn_deallocate(report->places_allocator, report->anchor_wraps,
                          report->anchor_wrap_count * sizeof(*report->anchor_wraps),
                          _Alignof(litryn_publishing_anchor_wrap));
        report->anchor_wraps = NULL;
        report->anchor_wrap_count = 0;
    }
    if (report && report->places)
    {
        litryn_deallocate(report->places_allocator, report->places,
                          report->place_count * sizeof(*report->places),
                          _Alignof(litryn_publishing_text_place));
        report->places = NULL;
        report->place_count = 0;
    }
    if (report && report->grown)
    {
        litryn_deallocate(report->counts_allocator, report->grown,
                          report->grown_count * sizeof(int64_t), _Alignof(int64_t));
        report->grown = NULL;
        report->grown_count = 0;
    }
    if (report && report->counts)
    {
        litryn_deallocate(report->counts_allocator, report->counts,
                          (report->count + report->after_count) * sizeof(unsigned),
                          _Alignof(unsigned));
        report->counts = NULL;
        report->after = NULL;
    }
}

litryn_result litryn_native_flow_report_counts(litryn_native_flow_report *report,
                                               litryn_allocator a, const unsigned *counts,
                                               size_t count, size_t after_count)
{
    if (!report || !litryn_allocator_is_valid(a) || after_count > SIZE_MAX - count ||
        count + after_count > SIZE_MAX / sizeof(unsigned))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    report->counts = NULL;
    report->after = NULL;
    report->grown = NULL;
    report->grown_count = 0;
    report->count = count;
    report->after_count = after_count;
    report->counts_allocator = a;
    report->marks = (litryn_native_page_marks){.allocator = a};
    if (!count && !after_count)
    {
        return LITRYN_OK;
    }
    const size_t all = count + after_count;
    TRY(litryn_allocate(a, all * sizeof(unsigned), _Alignof(unsigned), (void **)&report->counts));
    memset(report->counts, 0, all * sizeof(unsigned));
    if (counts)
    {
        memcpy(report->counts, counts, count * sizeof(unsigned));
    }
    report->after = report->counts + count;
    return LITRYN_OK;
}

litryn_result litryn_native_flow_report_grown(litryn_native_flow_report *report,
                                              const int64_t *grown, size_t count)
{
    if (!report || report->grown || !litryn_allocator_is_valid(report->counts_allocator) ||
        count > SIZE_MAX / sizeof(int64_t))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!count)
    {
        return LITRYN_OK;
    }
    TRY(litryn_allocate(report->counts_allocator, count * sizeof(int64_t), _Alignof(int64_t),
                        (void **)&report->grown));
    for (size_t k = 0; k < count; ++k)
    {
        report->grown[k] = grown ? grown[k] : -LITRYN_PUBLISHING_GROW_PROVISIONAL;
    }
    report->grown_count = count;
    return LITRYN_OK;
}

/* Whether each auto-size frame's story took the text area the graph was built with: its
 * measured area (litryn_text_layout_report.grown) the one sized, one unit at least. */
static bool grown_held(const litryn_native_publication *p, const litryn_publishing_view *graph,
                       const int64_t *grown, size_t count, bool exact)
{
    if (graph->grown_count != count || (count && !grown))
    {
        return false;
    }
    const publication_child *children = p->children.data;
    for (size_t f = 0; f < graph->source_frame_count; ++f)
    {
        const litryn_publishing_frame *frame = &graph->frames[f];
        if (!frame->grow)
        {
            continue;
        }
        if (frame->grown >= count || frame->story >= p->children.length ||
            !children[frame->story].current)
        {
            return false;
        }
        const litryn_text_layout_report *layout = &children[frame->story].current->layout;
        const int64_t taken = layout->grown > 1 ? layout->grown : 1;
        const int64_t sized = grown[frame->grown] > 1 ? grown[frame->grown] : 1;
        if (!frame->grow_measured || taken != sized || (exact && layout->overset))
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_native_publication_flow_check(const litryn_native_publication *p,
                                                   const litryn_publishing_view *graph,
                                                   const litryn_native_flow_report *flow)
{
    if (!p || !graph || !flow || flow->count != graph->sequence_count ||
        p->children.length != graph->story_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const publication_child *children = p->children.data;
    for (size_t t = 0; t < graph->sequence_count; ++t)
    {
        const litryn_publishing_sequence *sequence = &graph->sequences[t];
        if (sequence->occurrences != flow->counts[t])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* The final composition must use exactly the sized occurrences. */
        const unsigned used =
            frame_occurrence(graph, children[sequence->story].current->layout.last_frame, t);
        const unsigned floor = sequence->minimum;
        if ((used > floor ? used : floor) != sequence->occurrences)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return grown_held(p, graph, flow->grown, flow->grown_count, false)
               ? LITRYN_OK
               : LITRYN_ERROR_INVALID_ARGUMENT;
}

bool litryn_native_publication_flow_exact(const litryn_native_publication *p,
                                          const litryn_publishing_view *graph,
                                          const litryn_native_flow_report *flow)
{
    if (litryn_native_publication_flow_check(p, graph, flow) != LITRYN_OK)
    {
        return false;
    }
    const publication_child *children = p->children.data;
    for (size_t t = 0; t < graph->sequence_count; ++t)
    {
        if (children[graph->sequences[t].story].current->layout.overset)
        {
            return false;
        }
    }
    return grown_held(p, graph, flow->grown, flow->grown_count, true);
}

/* Counts for flow `t` from its story's layout (litryn_native_publication_flow_estimate). */
static bool sequence_estimate(const litryn_publishing_view *graph, size_t t,
                              const litryn_text_layout_report *layout, unsigned *count)
{
    const litryn_publishing_sequence *sequence = &graph->sequences[t];
    const unsigned used = frame_occurrence(graph, layout->last_frame, t);
    const unsigned floor = sequence->minimum;
    if (!layout->overset)
    {
        *count = used > floor ? used : floor;
        return true;
    }
    if (used < sequence->occurrences || !used || !layout->placed_lines ||
        layout->selected_lines <= layout->placed_lines)
    {
        return false;
    }
    const litryn_u64 rest = layout->selected_lines - layout->placed_lines;
    if (rest > (UINT64_MAX - layout->placed_lines) / used)
    {
        return false;
    }
    const litryn_u64 more = (rest * used + layout->placed_lines - 1) / layout->placed_lines;
    const litryn_u64 most =
        (litryn_u64)LITRYN_PUBLISHING_PAGE_NUMBERS - graph->page_count + sequence->occurrences;
    if (more > most - used)
    {
        return false;
    }
    *count = (unsigned)(used + more);
    return true;
}

bool litryn_native_publication_flow_estimate(const litryn_native_publication *p,
                                             const litryn_publishing_view *graph, unsigned *counts)
{
    if (!p || !graph || !counts || p->children.length != graph->story_count)
    {
        return false;
    }
    const publication_child *children = p->children.data;
    for (size_t t = 0; t < graph->sequence_count; ++t)
    {
        if (!sequence_estimate(graph, t, &children[graph->sequences[t].story].current->layout,
                               &counts[t]))
        {
            return false;
        }
    }
    return true;
}

bool litryn_native_publication_flow_estimate_stopped(const litryn_publishing_view *graph,
                                                     size_t story,
                                                     const litryn_text_layout_report *layout,
                                                     unsigned *counts)
{
    if (!graph || !layout || !counts || !layout->placement_stopped || story >= graph->story_count)
    {
        return false;
    }
    for (size_t t = 0; t < graph->sequence_count; ++t)
    {
        if (graph->sequences[t].story != story)
        {
            counts[t] = graph->sequences[t].occurrences;
        }
        else if (!sequence_estimate(graph, t, layout, &counts[t]))
        {
            return false;
        }
    }
    return true;
}

void litryn_native_publication_stops(const litryn_native_publication *p, size_t *lowest,
                                     size_t *highest)
{
    *lowest = SIZE_MAX;
    *highest = p->stop;
    const publication_child *c = p->children.data;
    for (size_t i = 0; i < p->children.length; ++i)
    {
        litryn_text_display_view v;
        if (c[i].current && c[i].current->frame &&
            litryn_text_display_get(litryn_render_frame_display(c[i].current->frame), &v) ==
                LITRYN_OK &&
            v.exact_pages < v.page_count)
        {
            *lowest = v.exact_pages < *lowest ? v.exact_pages : *lowest;
        }
    }
}

litryn_result litryn_native_publication_create(litryn_allocator a,
                                               const litryn_native_publication_request *q,
                                               litryn_native_publication **out,
                                               litryn_native_publication_report *report)
{
    if (!q || !out || !report || !litryn_allocator_is_valid(a) || !q->syntax || !q->fonts ||
        !q->publication || !q->document.document.publishing ||
        (q->reuse == NULL) != (q->reuse_count == 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_view graph;
    TRY(litryn_publishing_get(q->document.document.publishing, &graph));
    if (q->reuse && q->reuse_count != graph.story_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *report = (litryn_native_publication_report){.document_remaining = q->document.limits,
                                                 .projection_remaining = q->projection,
                                                 .capture_remaining = q->capture};
    if (q->storage_bytes < sizeof(litryn_native_publication))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_native_publication *p = NULL;
    TRY(litryn_allocate(a, sizeof(*p), _Alignof(litryn_native_publication), (void **)&p));
    *p = (litryn_native_publication){.caller = a,
                                     .allocator = {p, allocate, release},
                                     .live = sizeof(*p),
                                     .peak = sizeof(*p),
                                     .cap = q->storage_bytes,
                                     .semantics = litryn_document_semantics_retain(q->semantics),
                                     .stop = q->exact_pages};
    litryn_held_text_init(&p->names, p->allocator);
    litryn_result r = produce(p, q, &graph, report);
    continuations_settle(q->reference_search ? NULL : q->stories);
    report->live_bytes = p->live;
    report->peak_bytes = p->peak;
    if (r != LITRYN_OK)
    {
        if (r == LITRYN_ERROR_OUT_OF_MEMORY && p->limited)
        {
            r = LITRYN_ERROR_LIMIT;
        }
        litryn_native_publication_destroy(p);
        return r;
    }
    *out = p;
    return LITRYN_OK;
}

const litryn_native_scene *litryn_native_publication_scene(const litryn_native_publication *p)
{
    return p ? p->scene : NULL;
}

litryn_result litryn_native_publication_source(const litryn_native_publication *p,
                                               const unsigned char **bytes, size_t *length)
{
    if (!p || !bytes || !length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *bytes = p->source.data;
    *length = p->source.length;
    return LITRYN_OK;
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
typedef struct made_unit
{
    size_t at;
    litryn_section_unit *unit;
} made_unit;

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

typedef struct snapshot_unit
{
    const unsigned char *bytes;
    size_t length, index;
} snapshot_unit;

static bool snapshot_equal(const snapshot_unit *a, const snapshot_unit *b)
{
    return a->length == b->length &&
           (a->bytes == b->bytes || !a->length || !memcmp(a->bytes, b->bytes, a->length));
}

/* A unit's key for matching: its length and its first and last 64 bytes (FNV-1a), equal units
 * having equal keys; candidates are compared whole. */
static uint64_t snapshot_key(const snapshot_unit *u)
{
    uint64_t h = 1469598103934665603u ^ (uint64_t)u->length;
    const size_t head = u->length < 64 ? u->length : 64;
    const size_t tail = u->length - head < 64 ? u->length - head : 64;
    for (size_t i = 0; i < head; ++i)
    {
        h = (h ^ u->bytes[i]) * 1099511628211u;
    }
    for (size_t i = u->length - tail; i < u->length; ++i)
    {
        h = (h ^ u->bytes[i]) * 1099511628211u;
    }
    return h;
}

/* map[now[i].index] = 1 + old[j].index for each unit of now matched to an equal one of old: the
 * common prefix and suffix, then between them by content, the one after the last matched first,
 * so inserted or removed units shift the rest (a paragraph inserted at 550 pages would otherwise
 * resend 9,600 equal units). Without room for the table, by place. */
static void snapshot_align(litryn_allocator a, const snapshot_unit *now, size_t n,
                           const snapshot_unit *old, size_t m, size_t *map)
{
    const size_t common = n < m ? n : m;
    size_t prefix = 0;
    while (prefix < common && snapshot_equal(&now[prefix], &old[prefix]))
    {
        map[now[prefix].index] = old[prefix].index + 1;
        ++prefix;
    }
    size_t suffix = 0;
    while (suffix < common - prefix && snapshot_equal(&now[n - 1 - suffix], &old[m - 1 - suffix]))
    {
        map[now[n - 1 - suffix].index] = old[m - 1 - suffix].index + 1;
        ++suffix;
    }
    const size_t first = prefix;
    const size_t end = m - suffix; /* Old units [first, end) are unmatched. */
    size_t slots = 16;
    while (slots < 2 * (end - first) && slots <= SIZE_MAX / 4)
    {
        slots *= 2;
    }
    size_t *table = NULL; /* 1 + an old unit's position, or zero. */
    if (end > first &&
        litryn_allocate(a, slots * sizeof(size_t), _Alignof(size_t), (void **)&table) != LITRYN_OK)
    {
        table = NULL;
    }
    if (!table)
    {
        for (size_t i = prefix; i + suffix < common; ++i)
        {
            if (snapshot_equal(&now[i], &old[i]))
            {
                map[now[i].index] = old[i].index + 1;
            }
        }
        return;
    }
    memset(table, 0, slots * sizeof(size_t));
    for (size_t j = first; j < end; ++j)
    {
        size_t at = (size_t)snapshot_key(&old[j]) & (slots - 1);
        while (table[at])
        {
            at = (at + 1) & (slots - 1);
        }
        table[at] = j + 1;
    }
    size_t next = first; /* The old unit after the last matched. */
    for (size_t i = prefix; i + suffix < n; ++i)
    {
        size_t found = SIZE_MAX;
        if (next < end && snapshot_equal(&now[i], &old[next]))
        {
            found = next;
        }
        else
        {
            /* At most 64 probes: units alike at both ends cluster, and one not found is sent. */
            size_t at = (size_t)snapshot_key(&now[i]) & (slots - 1);
            for (size_t probes = 0; table[at] && found == SIZE_MAX && probes < 64;
                 at = (at + 1) & (slots - 1), ++probes)
            {
                if (snapshot_equal(&now[i], &old[table[at] - 1]))
                {
                    found = table[at] - 1;
                }
            }
        }
        if (found != SIZE_MAX)
        {
            map[now[i].index] = old[found].index + 1;
            next = found + 1;
        }
    }
    litryn_deallocate(a, table, slots * sizeof(size_t), _Alignof(size_t));
}

static int unit_by_length(const void *x, const void *y)
{
    const size_t a = ((const snapshot_unit *)x)->length;
    const size_t b = ((const snapshot_unit *)y)->length;
    return (a > b) - (a < b);
}

/* map for each unit of now[0, n) still unmatched: a unit of the last publication's with its bytes,
 * stated ones included, since units alike in content (contexts of one style, written relative to
 * their unit) are common and any equal one serves. The last's units are read once, each looked up
 * among the unmatched ones of its length; each unmatched unit is compared at most 64 times, and one
 * not found is sent. Without room, none is matched. */
static void snapshot_match_rest(litryn_allocator a, const litryn_publication_retention *r,
                                const snapshot_unit *now, size_t n, size_t *map)
{
    size_t u = 0;
    for (size_t i = 0; i < n; ++i)
    {
        u += !map[now[i].index] && now[i].length;
    }
    if (!u)
    {
        return;
    }
    size_t slots = 16;
    while (slots < 2 * u && slots <= SIZE_MAX / 4)
    {
        slots *= 2;
    }
    /* The unmatched units by length, each with its comparisons; a table of their lengths, each
     * slot 1 + the first of its length; and each length's live end. */
    snapshot_unit *left = NULL;
    size_t *compared = NULL;
    size_t *table = NULL;
    size_t *end = NULL;
    const bool room =
        litryn_allocate(a, u * sizeof(*left), _Alignof(snapshot_unit), (void **)&left) ==
            LITRYN_OK &&
        litryn_allocate(a, u * sizeof(size_t), _Alignof(size_t), (void **)&compared) == LITRYN_OK &&
        litryn_allocate(a, u * sizeof(size_t), _Alignof(size_t), (void **)&end) == LITRYN_OK &&
        litryn_allocate(a, slots * sizeof(size_t), _Alignof(size_t), (void **)&table) == LITRYN_OK;
    if (room)
    {
        size_t k = 0;
        for (size_t i = 0; i < n; ++i)
        {
            if (!map[now[i].index] && now[i].length)
            {
                left[k++] = now[i];
            }
        }
        qsort(left, u, sizeof(*left), unit_by_length);
        memset(table, 0, slots * sizeof(size_t));
        memset(compared, 0, u * sizeof(size_t));
        for (size_t first = 0; first < u;)
        {
            size_t last = first;
            while (last < u && left[last].length == left[first].length)
            {
                ++last;
            }
            end[first] = last;
            size_t slot = (size_t)(left[first].length * 0x9E3779B97F4A7C15u) & (slots - 1);
            while (table[slot])
            {
                slot = (slot + 1) & (slots - 1);
            }
            table[slot] = first + 1;
            first = last;
        }
        for (size_t j = 0; j < r->snapshot_count; ++j)
        {
            const litryn_section_unit *old = r->snapshot_units[j];
            if (!old || !old->length)
            {
                continue;
            }
            size_t slot = (size_t)(old->length * 0x9E3779B97F4A7C15u) & (slots - 1);
            while (table[slot] && left[table[slot] - 1].length != old->length)
            {
                slot = (slot + 1) & (slots - 1);
            }
            if (!table[slot])
            {
                continue;
            }
            /* The live ones of this length stand at [first, end[first]): one matched, or
             * compared 64 times, is swapped past the end. */
            const size_t first = table[slot] - 1;
            for (size_t i = first; i < end[first];)
            {
                const bool equal =
                    !memcmp(litryn_section_unit_bytes(old), left[i].bytes, old->length);
                if (equal)
                {
                    map[left[i].index] = j + 1;
                }
                if (equal || ++compared[i] == 64)
                {
                    const size_t back = --end[first];
                    const snapshot_unit unit = left[i];
                    const size_t count = compared[i];
                    left[i] = left[back];
                    compared[i] = compared[back];
                    left[back] = unit;
                    compared[back] = count;
                    continue;
                }
                ++i;
            }
        }
    }
    litryn_deallocate(a, left, u * sizeof(*left), _Alignof(snapshot_unit));
    litryn_deallocate(a, compared, u * sizeof(size_t), _Alignof(size_t));
    litryn_deallocate(a, end, u * sizeof(size_t), _Alignof(size_t));
    litryn_deallocate(a, table, slots * sizeof(size_t), _Alignof(size_t));
}

/* The snapshot units (kind 3) of unit_reuse's map: each this sections publication's unit whose
 * bytes are a unit of the last one's, by its ordinal there. A unit both refer to (a chunk taken
 * by reference, held by the retention since) is stated unread; the rest are matched by content
 * among the units neither holds (snapshot_align), so a paragraph inserted moves no unit. Then
 * the retention holds this publication's units for the next: those it refers to, those made for
 * its chunks (made, by output offset ascending) and a copy of each other. A unit not held is
 * simply not stated next time. */
static litryn_result snapshot_reuse(litryn_allocator a, litryn_publication_retention *r,
                                    const litryn_vector *html, const litryn_vector *pieces,
                                    const litryn_vector *made, size_t *map, size_t map_count)
{
    const unsigned char *bytes = html->data;
    const size_t directory_bytes = (size_t)be64_field(bytes + 40);
    const unsigned char *directory = bytes + html->length - directory_bytes;
    const size_t entries = directory_bytes / 16;
    if (entries != map_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t n = 0;
    for (size_t i = 0; i < entries; ++i)
    {
        n += directory[i * 16 + 7] == 3;
    }
    snapshot_unit *now = NULL;
    litryn_section_unit **units = NULL;
    size_t *table = NULL;
    const size_t m = r->snapshot_count;
    size_t slots = 16;
    while (slots < 2 * m && slots <= SIZE_MAX / 4)
    {
        slots *= 2;
    }
    litryn_result status =
        litryn_allocate(a, (n ? n : 1) * sizeof(*now), _Alignof(snapshot_unit), (void **)&now);
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(r->allocator, (n ? n : 1) * sizeof(*units),
                                 _Alignof(litryn_section_unit *), (void **)&units);
    }
    if (status == LITRYN_OK && m)
    {
        status = litryn_allocate(a, slots * sizeof(size_t), _Alignof(size_t), (void **)&table);
    }
    if (status != LITRYN_OK)
    {
        litryn_deallocate(a, now, (n ? n : 1) * sizeof(*now), _Alignof(snapshot_unit));
        litryn_deallocate(r->allocator, units, (n ? n : 1) * sizeof(*units),
                          _Alignof(litryn_section_unit *));
        snapshot_state_release(r);
        return status;
    }
    memset(units, 0, (n ? n : 1) * sizeof(*units));
    /* The last publication's units by address: 1 + the ordinal, or zero. */
    if (table)
    {
        memset(table, 0, slots * sizeof(size_t));
        for (size_t j = 0; j < m; ++j)
        {
            if (!r->snapshot_units[j])
            {
                continue;
            }
            size_t at = (size_t)(((uintptr_t)r->snapshot_units[j] >> 4) * 0x9E3779B97F4A7C15u) &
                        (slots - 1);
            while (table[at])
            {
                at = (at + 1) & (slots - 1);
            }
            table[at] = j + 1;
        }
    }
    const made_unit *made_at = made ? made->data : NULL;
    const size_t made_count = made ? made->length : 0;
    size_t next_made = 0;
    output_cursor cursor = {0};
    size_t at = 48;
    size_t k = 0;
    bool *stated = NULL; /* Old units stated by address, left out of the content match. */
    if (m && litryn_allocate(a, m * sizeof(bool), _Alignof(bool), (void **)&stated) == LITRYN_OK)
    {
        memset(stated, 0, m * sizeof(bool));
    }
    for (size_t i = 0; status == LITRYN_OK && i < entries; ++i)
    {
        const size_t size = (size_t)be64_field(directory + i * 16 + 8);
        if (directory[i * 16 + 7] == 3)
        {
            litryn_section_unit *held = NULL;
            const unsigned char *unit = output_at(html, pieces, &cursor, at, size, &held);
            while (next_made < made_count && made_at[next_made].at < at)
            {
                ++next_made;
            }
            if (!held && next_made < made_count && made_at[next_made].at == at &&
                made_at[next_made].unit->length == size)
            {
                held = made_at[next_made].unit;
            }
            if (!unit)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            now[k] = (snapshot_unit){unit, size, i};
            map[i] = 0;
            if (held && table)
            {
                size_t slot = (size_t)(((uintptr_t)held >> 4) * 0x9E3779B97F4A7C15u) & (slots - 1);
                for (; table[slot]; slot = (slot + 1) & (slots - 1))
                {
                    if (r->snapshot_units[table[slot] - 1] == held)
                    {
                        map[i] = table[slot];
                        if (stated)
                        {
                            stated[table[slot] - 1] = true;
                        }
                        break;
                    }
                }
            }
            /* A unit of this publication's own allocator lives no longer than it: copied. */
            if (held && !(held->allocator.user == a.user && held->allocator.allocate == a.allocate))
            {
                litryn_section_unit_hold(held);
                units[k] = held;
            }
            else if (litryn_section_unit_create(r->allocator, unit, size, &units[k]) != LITRYN_OK)
            {
                units[k] = NULL;
            }
            ++k;
        }
        at += size;
    }
    /* Between those stated, by content: the units of each left after them. */
    size_t unstated = n; /* now[0, unstated) holds every unit not stated. */
    if (status == LITRYN_OK && m && stated)
    {
        snapshot_unit *old = NULL;
        size_t left = 0;
        for (size_t j = 0; j < m; ++j)
        {
            left += !stated[j] && r->snapshot_units[j];
        }
        if (left && litryn_allocate(a, left * sizeof(*old), _Alignof(snapshot_unit),
                                    (void **)&old) == LITRYN_OK)
        {
            size_t o = 0;
            for (size_t j = 0; j < m; ++j)
            {
                const litryn_section_unit *u = r->snapshot_units[j];
                if (!stated[j] && u)
                {
                    old[o++] = (snapshot_unit){litryn_section_unit_bytes(u), u->length, j};
                }
            }
            unstated = 0;
            for (size_t j = 0; j < n; ++j)
            {
                if (!map[now[j].index])
                {
                    now[unstated++] = now[j];
                }
            }
            snapshot_align(a, now, unstated, old, left, map);
            litryn_deallocate(a, old, left * sizeof(*old), _Alignof(snapshot_unit));
        }
    }
    /* Then each still unmatched, among every unit the last held (snapshot_match_rest). */
    if (status == LITRYN_OK && m)
    {
        snapshot_match_rest(a, r, now, unstated, map);
    }
    if (stated)
    {
        litryn_deallocate(a, stated, m * sizeof(bool), _Alignof(bool));
    }
    if (table)
    {
        litryn_deallocate(a, table, slots * sizeof(size_t), _Alignof(size_t));
    }
    litryn_deallocate(a, now, (n ? n : 1) * sizeof(*now), _Alignof(snapshot_unit));
    snapshot_state_release(r);
    if (status != LITRYN_OK || !n)
    {
        units_release(r->allocator, units, n ? n : 1);
        return status;
    }
    r->snapshot_units = units;
    r->snapshot_count = n;
    return LITRYN_OK;
}

/* Per directory entry of a sections artifact: 1 + the ordinal of the previous sections
 * publication's unit of the same kind that this unit is byte for byte, because it was copied from
 * the retained pages that publication left: the outline definitions element, a page's paint or a
 * packet unit; or because it is the definition of a file's picture with the same digest, whose
 * bytes the digest decides; else 0. `old_definitions`: that publication's first paint unit was
 * its definitions element; its next `old_count` were picture definitions, with `old_images`
 * their digests (or empty), so its pages' ordinals start after both. Kind 0 units are never
 * marked, and snapshot units by snapshot_reuse. */
static litryn_result unit_reuse_map(const litryn_allocator *allocator, const litryn_vector *html,
                                    const litryn_text_svg_paging *paging,
                                    const litryn_vector *page_units,
                                    const litryn_vector *line_units, const size_t *kept_from,
                                    litryn_section_unit *const *fresh, size_t units,
                                    bool old_definitions, size_t old_count,
                                    const litryn_vector *old_images, litryn_vector *out)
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
    TRY(litryn_vector_init(out, *allocator, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_reserve_exact(out, entries ? entries : 1));
    const bool definitions = paging->definitions[1] > paging->definitions[0];
    /* A file's picture definition is its digest's: the same digest's unit before is its bytes. */
    const litryn_text_svg_image_unit *images =
        paging->image_units ? paging->image_units->data : NULL;
    const size_t image_count = images ? paging->image_units->length : 0;
    const unsigned char *old_digests =
        old_images && old_images->length == 32 * old_count ? old_images->data : NULL;
    size_t paint = 0;
    size_t packet = 0;
    size_t line = 0;
    const size_t *page_same = page_units ? page_units->data : NULL;
    const size_t *line_same = line_units ? line_units->data : NULL;
    for (size_t i = 0; i < entries; ++i)
    {
        const unsigned kind = directory[i * 16 + 7];
        size_t same = 0;
        if (kind == 1)
        {
            const size_t lead = definitions ? 1 : 0;
            if (definitions && paint == 0)
            {
                same = paging->reused_definitions && old_definitions ? 1 : 0;
            }
            else if (paint - lead < image_count)
            {
                const unsigned char *digest = images[paint - lead].digest;
                for (size_t k = 0; old_digests && k < old_count && !same; ++k)
                {
                    same = memcmp(old_digests + 32 * k, digest, 32)
                               ? 0
                               : (old_definitions ? 1 : 0) + k + 1;
                }
            }
            else
            {
                /* A page's lead or the rest after one of its lines (paint_reuse). */
                const size_t q = paint - lead - image_count;
                same = page_same && q < page_units->length ? page_same[q] : 0;
            }
            ++paint;
        }
        else if (kind == 5)
        {
            same = line_same && line < line_units->length ? line_same[line] : 0;
            ++line;
        }
        else if (kind == 2)
        {
            if (packet >= units)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            /* A kept unit is the retained one's, the previous publication's unit of this kind two
             * after it (the bindings and components come first); a unit made from this packet is
             * new, though the output refers to it. */
            same =
                packet >= 2 && kept_from && kept_from[packet - 2] && !(fresh && fresh[packet - 2])
                    ? kept_from[packet - 2] + 2
                    : 0;
            ++packet;
        }
        TRY(litryn_vector_append(out, &same, 1));
    }
    return packet == units ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* With records other than the last publication's retention (records_of): the wire reuses the
 * units the last sections held, so each kept unit is that publication's own unit, found by the unit
 * itself (1 + its index there, 0: none, sent whole), and a page referring to paint refers to that
 * page's last paint only where the last publication's page held that very unit (a pending page's
 * always does). */
static litryn_result last_units(litryn_allocator a, const litryn_publication_retention *last,
                                const litryn_publication_retention *records,
                                const size_t *kept_from, size_t units, const bool *reused_pages,
                                size_t pages, size_t pending, size_t **out_from, bool **out_pages)
{
    size_t slots = 16;
    while (slots / 2 < last->packet_count && slots < SIZE_MAX / 2 / sizeof(size_t))
    {
        slots *= 2;
    }
    size_t *table = NULL;
    size_t *from = NULL;
    bool *same = NULL;
    litryn_result r = litryn_allocate(a, slots * sizeof(size_t), _Alignof(size_t), (void **)&table);
    r = r == LITRYN_OK ? litryn_allocate(a, (units ? units : 1) * sizeof(size_t), _Alignof(size_t),
                                         (void **)&from)
                       : r;
    r = r == LITRYN_OK
            ? litryn_allocate(a, (pages ? pages : 1) * sizeof(bool), _Alignof(bool), (void **)&same)
            : r;
    if (r != LITRYN_OK)
    {
        litryn_deallocate(a, table, slots * sizeof(size_t), _Alignof(size_t));
        litryn_deallocate(a, from, (units ? units : 1) * sizeof(size_t), _Alignof(size_t));
        return r;
    }
    memset(table, 0, slots * sizeof(size_t));
    for (size_t j = 0; j < last->packet_count && last->packet_count < slots; ++j)
    {
        if (last->packets[j])
        {
            size_t at =
                (size_t)(((uintptr_t)last->packets[j] >> 4) * 0x9E3779B97F4A7C15u) & (slots - 1);
            while (table[at])
            {
                at = (at + 1) & (slots - 1);
            }
            table[at] = j + 1;
        }
    }
    for (size_t k = 0; k < units; ++k)
    {
        from[k] = 0;
        const litryn_section_unit *u =
            kept_from && kept_from[k] && kept_from[k] <= records->packet_count
                ? records->packets[kept_from[k] - 1]
                : NULL;
        size_t at = u ? (size_t)(((uintptr_t)u >> 4) * 0x9E3779B97F4A7C15u) & (slots - 1) : 0;
        for (; u && table[at]; at = (at + 1) & (slots - 1))
        {
            if (last->packets[table[at] - 1] == u)
            {
                from[k] = table[at];
                break;
            }
        }
    }
    for (size_t i = 0; i < pages; ++i)
    {
        same[i] = reused_pages && reused_pages[i] &&
                  (i >= pending || (i < last->pages && i < records->pages && last->paints &&
                                    records->paints && last->paints[i] == records->paints[i]));
    }
    litryn_deallocate(a, table, slots * sizeof(size_t), _Alignof(size_t));
    *out_from = from;
    *out_pages = same;
    return LITRYN_OK;
}

/* The cold oracle: the same scene painted and serialized from nothing must give exactly the
 * artifact the retained pages gave; any difference refuses this publication. */
/* Whether bytes equal a sections output: its buffer with its pieces in place. */
static bool sections_equal(const unsigned char *bytes, size_t length, const litryn_vector *html,
                           const litryn_vector *pieces)
{
    const litryn_section_piece *piece = pieces ? pieces->data : NULL;
    const size_t count = pieces ? pieces->length : 0;
    size_t logical = 0;
    size_t buffer = 0;
    for (size_t k = 0; k <= count; ++k)
    {
        const size_t end = k < count ? piece[k].at : html->length + logical - buffer;
        const size_t run = end - logical;
        if (end < logical || run > html->length - buffer || end > length ||
            memcmp(bytes + logical, (const unsigned char *)html->data + buffer, run))
        {
            return false;
        }
        logical = end;
        buffer += run;
        if (k < count)
        {
            if (piece[k].length > length - logical ||
                memcmp(bytes + logical, piece[k].bytes, piece[k].length))
            {
                return false;
            }
            logical += piece[k].length;
        }
    }
    return logical == length && buffer == html->length;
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

static litryn_result verify_cold(litryn_native_publication *p, litryn_evaluated_identity identity,
                                 const litryn_native_html_story *stories,
                                 const litryn_text_svg_paging *warm,
                                 const litryn_native_html_parts *reused,
                                 litryn_text_svg_limits limits, size_t cap,
                                 const litryn_vector *html, const litryn_vector *pieces)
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
    if (r == LITRYN_OK && !sections_equal(cold.data, cold.length, html, pieces))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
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

/* Each packet unit after the bindings and components that no retained unit stands for, made from
 * the packet now: the output refers to it instead of holding a copy, and the retention takes it
 * over. Retained units no unit was kept from are released at once (nothing reads them again).
 * Without verify, which encodes the whole packet cold, the packet then keeps only the units before
 * the pages. NULL, with the packet and retention unchanged, when a unit cannot be made: the output
 * then holds those units itself. */
/* Per page, the repainted page's paint as its own unit (NULL for a page the svg left out, which a
 * retained unit stands for), each then taken out of svg: its span is left empty where the page
 * stood, as a reused page's is, and *was receives the spans as painted. NULL, svg unchanged, when
 * any unit cannot be made (retention only reuses less). */
static litryn_section_unit **made_paints(litryn_allocator a,
                                         litryn_publication_retention *retention,
                                         litryn_vector *svg, size_t *spans, const bool *reused,
                                         const litryn_text_svg_page_retained *kept, size_t pages,
                                         size_t **was)
{
    litryn_section_unit **made = NULL;
    if (pages > SIZE_MAX / 2 / sizeof(size_t) ||
        litryn_allocate(a, pages * sizeof(*made), _Alignof(litryn_section_unit *),
                        (void **)&made) != LITRYN_OK)
    {
        return NULL;
    }
    if (litryn_allocate(a, 2 * pages * sizeof(size_t), _Alignof(size_t), (void **)was) != LITRYN_OK)
    {
        litryn_deallocate(a, made, pages * sizeof(*made), _Alignof(litryn_section_unit *));
        *was = NULL;
        return NULL;
    }
    memcpy(*was, spans, 2 * pages * sizeof(size_t));
    bool ok = true;
    size_t previous = 0;
    for (size_t i = 0; i < pages; ++i)
    {
        made[i] = NULL;
        const bool referred = reused[i] && kept && kept[i].paint;
        ok = ok && spans[2 * i] >= previous && spans[2 * i + 1] >= spans[2 * i] &&
             spans[2 * i + 1] <= svg->length;
        previous = ok ? spans[2 * i + 1] : previous;
        if (ok && !referred && spans[2 * i + 1] > spans[2 * i])
        {
            ok = litryn_section_unit_create(retention->allocator,
                                            (const unsigned char *)svg->data + spans[2 * i],
                                            spans[2 * i + 1] - spans[2 * i], &made[i]) == LITRYN_OK;
        }
    }
    if (!ok)
    {
        units_release(a, made, pages);
        litryn_deallocate(a, *was, 2 * pages * sizeof(size_t), _Alignof(size_t));
        *was = NULL;
        return NULL;
    }
    /* The svg without the paint taken out, its later bytes moved down. */
    unsigned char *bytes = svg->data;
    size_t to = spans[0];
    for (size_t i = 0; i < pages; ++i)
    {
        const size_t end = i + 1 < pages ? spans[2 * i + 2] : svg->length;
        const size_t keep = made[i] ? spans[2 * i + 1] : spans[2 * i];
        spans[2 * i] = spans[2 * i + 1] = to;
        memmove(bytes + to, bytes + keep, end - keep);
        to += end - keep;
    }
    svg->length = to;
    (void)litryn_vector_shrink_exact(svg); /* Kept as it is when that cannot be allocated. */
    return made;
}

static litryn_section_unit **fresh_units(litryn_allocator a,
                                         litryn_publication_retention *retention,
                                         const litryn_publication_retention *records,
                                         litryn_vector *packet, const size_t *unit_ends,
                                         litryn_native_html_kept_unit *kept_units,
                                         const size_t *kept_from, size_t count, bool keep_packet)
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
        if (made && !kept_units[k + 2].bytes)
        {
            made = litryn_section_unit_create(retention->allocator, raw + unit_ends[k + 1] - absent,
                                              length, &fresh[k]) == LITRYN_OK;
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

/* Each page's first packet unit (after the bindings and components) from the bindings table: page
 * i's head and line units end where its head and lines bytes do. first has pages + 1 entries. */
static litryn_result packet_pages(const unsigned char *bindings, const size_t *ends, size_t count,
                                  size_t pages, size_t *first)
{
    if (count < 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t unit = 2;
    size_t at = ends[1];
    size_t t = LITRYN_NATIVE_PACKET_HEAD; /* Each page's entry: head and lines bytes, runs, then
                                           * 48 bytes a run. */
    for (size_t i = 0; i < pages; ++i)
    {
        const litryn_u64 head = le64_field(bindings + t);
        const litryn_u64 lines = le64_field(bindings + t + 8);
        const litryn_u64 runs = le64_field(bindings + t + 16);
        if (head > SIZE_MAX - at || lines > SIZE_MAX - at - head || unit >= count ||
            ends[unit] != at + head || runs > (ends[0] - t) / 48)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        t += 24 + (size_t)runs * 48;
        first[i] = unit - 2;
        at += (size_t)(head + lines);
        while (unit < count && ends[unit] <= at)
        {
            ++unit;
        }
        if (ends[unit - 1] != at)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    first[pages] = unit - 2;
    return unit == count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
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
        else if (now->record_publication == was[k].captured && !display && now->record_lines.length)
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

/* The first page left pending (PUBLISHING "Pending pages"): the fewest exact pages of a story
 * that stopped, or SIZE_MAX when none did. */
static size_t pending_from(const litryn_native_publication *p)
{
    size_t from = SIZE_MAX;
    const publication_child *c = p->children.data;
    for (size_t i = 0; i < p->children.length; ++i)
    {
        litryn_text_display_view d;
        if (c[i].current && c[i].current->frame &&
            litryn_text_display_get(litryn_render_frame_display(c[i].current->frame), &d) ==
                LITRYN_OK &&
            d.exact_pages < d.page_count && d.exact_pages < from)
        {
            from = d.exact_pages;
        }
    }
    return from;
}

/* This publication's paint_lines: each line's records where the paint wrote them (line_texts,
 * relative to its page's paint), or, on a page whose retained paint stands for it, that page's
 * line in the same place. A pending page (from `pending` on) keeps paint of other lines, so its
 * lines have none. On failure none, so no later line is copied from here. */
static void paint_lines_next(const litryn_publication_retention *retention,
                             const litryn_inspection_view *inspection, const size_t *spans,
                             const size_t *key_ends, const size_t *line_texts,
                             const size_t *line_keys, const litryn_text_svg_line_head *line_heads,
                             const size_t *line_cuts, const bool *referred, size_t pending,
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
    for (size_t l = 0; l < inspection->lines; ++l)
    {
        const size_t page = inspection->line_boxes[l].page;
        if (!l || inspection->line_boxes[l - 1].page != page)
        {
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
        else if (referred && referred[page] && page < pending &&
                 old_first + (l - first) < old_count && old[old_first + (l - first)].page == page)
        {
            pl = old[old_first + (l - first)];
        }
        (void)litryn_vector_append(out, &pl, 1); /* Reserved. */
    }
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
                            const litryn_publication_retention *retention, size_t pending,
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
        while (l < lines && inspection->line_boxes[l].page == i)
        {
            ++l;
        }
        const size_t first = out->cuts.length / 2;
        const litryn_publication_retention *painted = i < pending ? records : retention;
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

/* The paint units the last sections held (unit_reuse_map), each 1 + its ordinal among the last
 * publication's units of its kind, or 0: per page its kind 1 units (its lead, then the rest after
 * each line: page_units) and its kind 5 units (each line: line_units). A page referring to its
 * last paint (referred) cut alike is that page's units in order. On another page, a line moved
 * from the last publication (`from`, by the last one's paint_lines) is its unit there when the
 * bytes are, the rest after it likewise beside it, and the lead the same page's lead when equal.
 * `last` holds lead units before its pages (the outline definitions, the pictures). False when
 * the lists cannot be made. */
static bool paint_reuse(litryn_allocator a, const litryn_publication_retention *last, size_t lead,
                        const paint_cut_list *cuts, const bool *referred, const size_t *from,
                        const unsigned char *const *paint, const size_t *paint_lengths,
                        size_t pages, litryn_vector *page_units, litryn_vector *line_units)
{
    *page_units = *line_units = (litryn_vector){0};
    const size_t count = cuts->cuts.length / 2;
    if (litryn_vector_init(page_units, a, sizeof(size_t), _Alignof(size_t)) != LITRYN_OK ||
        litryn_vector_init(line_units, a, sizeof(size_t), _Alignof(size_t)) != LITRYN_OK ||
        litryn_vector_reserve_exact(page_units, pages + count ? pages + count : 1) != LITRYN_OK ||
        litryn_vector_reserve_exact(line_units, count ? count : 1) != LITRYN_OK)
    {
        litryn_vector_destroy(page_units);
        litryn_vector_destroy(line_units);
        return false;
    }
    size_t *kind1 = page_units->data;
    size_t *kind5 = line_units->data;
    page_units->length = pages + count;
    line_units->length = count;
    memset(kind1, 0, (pages + count) * sizeof(size_t));
    memset(kind5, 0, count * sizeof(size_t));
    /* The last publication's units of each page start at these ordinals. */
    const bool known = cuts_known(last) && last->paints;
    size_t *firsts = NULL; /* Per last page: its first kind 1 and kind 5 ordinals. */
    if (known && last->pages &&
        litryn_allocate(a, 2 * last->pages * sizeof(size_t), _Alignof(size_t), (void **)&firsts) !=
            LITRYN_OK)
    {
        litryn_vector_destroy(page_units);
        litryn_vector_destroy(line_units);
        return false;
    }
    for (size_t i = 0, one = lead, five = 0; known && i < last->pages; ++i)
    {
        size_t f = 0;
        size_t e = 0;
        page_cuts(last, i, &f, &e);
        firsts[2 * i] = one;
        firsts[2 * i + 1] = five;
        one += 1 + e - f;
        five += e - f;
    }
    const size_t *pairs = cuts->cuts.data;
    const size_t *ends = cuts->ends.data;
    const size_t *cut_lines = cuts->cut_lines.data;
    const size_t *old_pairs = known ? last->paint_cuts.data : NULL;
    const paint_line *old_lines = last ? last->paint_lines.data : NULL;
    const size_t old_line_count = last ? last->paint_lines.length : 0;
    size_t unit = 0; /* This page's first kind 1 unit among the pages'. */
    for (size_t i = 0; known && i < pages; unit += 1 + ends[i] - (i ? ends[i - 1] : 0), ++i)
    {
        const size_t first = i ? ends[i - 1] : 0;
        const size_t n = ends[i] - first;
        const unsigned char *bytes = paint ? paint[i] : NULL;
        const size_t length = paint ? paint_lengths[i] : 0;
        size_t of = 0;
        size_t oe = 0;
        if (i < last->pages)
        {
            page_cuts(last, i, &of, &oe);
        }
        if (referred && referred[i] && i < last->pages && oe - of == n &&
            (!n || !memcmp(old_pairs + 2 * of, pairs + 2 * first, 2 * n * sizeof(size_t))))
        {
            for (size_t k = 0; k <= n; ++k)
            {
                kind1[unit + k] = firsts[2 * i] + k + 1;
            }
            for (size_t k = 0; k < n; ++k)
            {
                kind5[first + k] = firsts[2 * i + 1] + k + 1;
            }
            continue;
        }
        if (!bytes)
        {
            continue;
        }
        /* The lead: the same page's, when its bytes are. */
        const size_t lead_end = n ? pairs[2 * first] : length;
        const litryn_section_unit *was = i < last->pages ? last->paints[i] : NULL;
        const size_t was_lead = !was ? 0 : oe > of ? old_pairs[2 * of] : was->length;
        if (was && was_lead == lead_end && !memcmp(litryn_section_unit_bytes(was), bytes, lead_end))
        {
            kind1[unit] = firsts[2 * i] + 1;
        }
        for (size_t k = 0; from && k < n; ++k)
        {
            const size_t line = cut_lines[first + k];
            const size_t o = line != SIZE_MAX && from[line] ? from[line] - 1 : SIZE_MAX;
            if (o >= old_line_count || old_lines[o].page >= last->pages ||
                old_lines[o].length == SIZE_MAX)
            {
                continue;
            }
            const paint_line *pl = &old_lines[o];
            size_t pf = 0;
            size_t pe = 0;
            page_cuts(last, pl->page, &pf, &pe);
            const litryn_section_unit *old = last->paints[pl->page];
            if (!old || pl->cut >= pe - pf || old_pairs[2 * (pf + pl->cut)] != pl->offset ||
                old_pairs[2 * (pf + pl->cut) + 1] - pl->offset != pl->length)
            {
                continue;
            }
            const size_t start = pairs[2 * (first + k)];
            const size_t end = pairs[2 * (first + k) + 1];
            const unsigned char *old_bytes = litryn_section_unit_bytes(old);
            if (end - start != pl->length ||
                memcmp(old_bytes + pl->offset, bytes + start, pl->length))
            {
                continue;
            }
            kind5[first + k] = firsts[2 * pl->page + 1] + pl->cut + 1;
            /* The rest after it, against the rest after it there. */
            const size_t rest = k + 1 < n ? pairs[2 * (first + k + 1)] : length;
            const size_t old_end = pl->offset + pl->length;
            const size_t old_rest =
                pl->cut + 1 < pe - pf ? old_pairs[2 * (pf + pl->cut + 1)] : old->length;
            if (rest - end == old_rest - old_end &&
                !memcmp(old_bytes + old_end, bytes + end, rest - end))
            {
                kind1[unit + 1 + k] = firsts[2 * pl->page] + 1 + pl->cut + 1;
            }
        }
    }
    if (firsts)
    {
        litryn_deallocate(a, firsts, 2 * last->pages * sizeof(size_t), _Alignof(size_t));
    }
    return true;
}

/* All temporary and final materialization shares the producer's live memory cap.
 * Previous HTML survives a failed reserialization. */
litryn_result litryn_native_publication_serialize(litryn_native_publication *p, bool sections,
                                                  size_t cap,
                                                  const litryn_authored_edit_post_selection *post,
                                                  litryn_native_report *report,
                                                  litryn_serialization_profile *profile)
{
    if (!p || !cap || !report)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_u64 began = litryn_native_cpu_now();
    p->limited = false;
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
    if (inspection.pages && !inspection.page_boxes)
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
    const size_t pending = pending_from(p);
    if (retention && pending < inspection.pages && !retention->stopped && retention->publication)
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
    /* Pages whose units the packet leaves out: their retained units stand for them, a head and a
     * unit per line, so only where the page has as many lines as it had units less one. */
    const bool *omitted = p->reuse == LITRYN_PUBLICATION_REUSE_VERIFY ? NULL : identical;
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
        size_t line = 0;
        for (size_t i = 0; r == LITRYN_OK && i < inspection.pages; ++i)
        {
            size_t lines = 0;
            while (line < inspection.lines && inspection.line_boxes[line].page == i)
            {
                ++lines;
                ++line;
            }
            size_t first;
            size_t count;
            kept_arg[i] = (litryn_packet_kept){0};
            if (omitted[i] && retained_page(records, i, &first, &count) && count == lines + 1)
            {
                for (size_t k = 0; k < count; ++k)
                {
                    kept_lengths[first + k] = records->packets[first + k]->length;
                }
                kept_arg[i] = (litryn_packet_kept){kept_lengths + first, count};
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
    if (r == LITRYN_OK)
    {
        /* Verify encodes every page, so its cold serialization checks each unit taken here. */
        r = litryn_native_inspection_segments(p->allocator, scene.inspection, scene.interaction,
                                              kept_arg, kept_lines, SIZE_MAX, &packet,
                                              &packet_ends);
    }
    /* Each page's first unit, and which retained unit each unit is (1 + its index, 0: none). */
    const size_t units = packet_ends.length >= 2 ? packet_ends.length - 2 : 0;
    size_t *first_unit = NULL;
    size_t *kept_from = NULL;
    if (r == LITRYN_OK && retention && packet_ends.length >= 2)
    {
        /* The retention's own: it takes this over with the units. */
        r = litryn_allocate(retention->allocator, (inspection.pages + 1) * sizeof(size_t),
                            _Alignof(size_t), (void **)&first_unit);
        if (r == LITRYN_OK)
        {
            r = packet_pages(packet.data, packet_ends.data, packet_ends.length, inspection.pages,
                             first_unit);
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
            const litryn_publication_retention *painted = i < pending ? records : retention;
            if (i < painted->pages)
            {
                page->paint = litryn_section_unit_bytes(painted->paints[i]);
                page->paint_length = painted->paints[i]->length;
                page->key = litryn_section_unit_bytes(painted->keys[i]);
                page->key_length = painted->keys[i]->length;
                if (painted->frames && painted->frames[i])
                {
                    page->frames = litryn_section_unit_bytes(painted->frames[i]);
                    page->frames_length = painted->frames[i]->length;
                }
            }
            /* The retained units are current when they are this page's exact relative bytes:
             * left out, by the page's proof; otherwise unit by unit. */
            const size_t from = first_unit[i];
            const size_t count = first_unit[i + 1] - from;
            size_t old;
            size_t old_count;
            const bool held = retained_page(records, i, &old, &old_count) && old_count == count;
            const bool left_out = held && kept_arg && kept_arg[i].count;
            size_t taken = 0;
            for (size_t k = 0; k < count; ++k)
            {
                const size_t u = from + k + 2;
                const size_t length = unit_ends[u] - unit_ends[u - 1];
                /* A line taken by proof (its bytes left out without verify), else this page's
                 * own retained unit when its bytes are the same. */
                const size_t line = from - i + k - 1;
                const size_t moved = !left_out && k && line_from ? line_from[line] : 0;
                const litryn_section_unit *was = moved  ? records->packets[moved - 1]
                                                 : held ? records->packets[old + k]
                                                        : NULL;
                const bool absent_here =
                    left_out || (moved && kept_lines && kept_lines[line] != SIZE_MAX);
                const bool same =
                    was &&
                    (left_out || absent_here ||
                     (was->length == length && !memcmp(litryn_section_unit_bytes(was),
                                                       raw + unit_ends[u - 1] - absent, length)));
                /* Under verify every line is encoded: a proved line whose unit is not its bytes
                 * refuses the publication. */
                if (moved && !same && !absent_here)
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (same)
                {
                    kept_units[u] = (litryn_native_html_kept_unit){litryn_section_unit_bytes(was),
                                                                   length, true, absent_here};
                    kept_from[from + k] = moved ? moved : old + k + 1;
                    ++taken;
                }
                absent += absent_here ? length : 0;
            }
            retention->reused_packet += taken == count;
        }
    }
    litryn_section_unit **fresh =
        r == LITRYN_OK && kept_units
            ? fresh_units(p->allocator, retention, records, &packet, packet_ends.data, kept_units,
                          kept_from, units, p->reuse == LITRYN_PUBLICATION_REUSE_VERIFY)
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
    for (size_t i = 0; r == LITRYN_OK && i < image_units.length; ++i)
    {
        const litryn_text_svg_image_unit *u =
            &((const litryn_text_svg_image_unit *)image_units.data)[i];
        const size_t pair[2] = {u->start, u->end};
        r = litryn_vector_append(&image_spans, pair, 2);
    }
    /* Each repainted page's paint, made its own retained unit straight from the svg and taken
     * out of it: the sections refer to it as to a reused page's, and the retention keeps it, so
     * the paint is held once rather than in the svg, the output and the retention. The svg keeps
     * the rest (the definitions, the pages' wrappers); paint_spans are where the pages stood. */
    litryn_section_unit **made_paint = NULL;
    size_t *paint_spans = NULL;
    if (r == LITRYN_OK && retention && reused_pages && spans.length == 2 * inspection.pages &&
        inspection.pages)
    {
        made_paint = made_paints(p->allocator, retention, &svg, spans.data, reused_pages,
                                 kept_pages, inspection.pages, &paint_spans);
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
        if (kept_paint)
        {
            litryn_deallocate(p->allocator, kept_paint, inspection.pages * sizeof(bool),
                              _Alignof(bool));
        }
    }
    litryn_serialization_begin(profile, 3);
    const litryn_page_box *page = inspection.pages ? inspection.page_boxes : NULL;
    litryn_native_html_parts parts = {
        .svg = svg.data,
        .svg_length = svg.length,
        .packet = packet.data,
        .packet_length = packet_length,
        .packet_ends = packet_ends.data,
        .packet_end_count = packet_ends.length,
        .packet_reuse = kept_units,
        .flat_snapshot = p->flat_snapshot,
        .page_spans = spans.data,
        .page_span_count = spans.length,
        .pending_pages = paging.pending_pages,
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
        /* No page has no body: the fields stay valid, unmeasured. */
        .measure = page ? (litryn_u64)(page->body_right - page->body_left) : 1,
        .page_extent = page ? (litryn_u64)(page->body_bottom - page->body_top) : 1};
    parts.publication_work[0] = packet_length;
    parts.publication_work[1] = packet_length;
    parts.paragraph_edits[19] = p->request.faces_kept;    /* The face selection taken. */
    parts.paragraph_edits[20] = p->request.graph_counted; /* No minimum graph built. */
    _Static_assert(LITRYN_NATIVE_STOP_CAUSES == 3, "pendingPages' counts (and one more)");
    parts.stops[0] = p->request.stop_passes;
    for (size_t k = 1; k < LITRYN_NATIVE_STOP_CAUSES; ++k)
    {
        parts.stops[k] = report->stops_refused[k];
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
            /* Stored chunks were written unshifted; a retained story moved by a shift writes its
             * own, as an origin without bytes does not move with the rest. */
            .chunk_units = children[i].shift ? NULL : child->chunk_units.data,
            .chunk_count = children[i].shift ? 0 : child->chunk_units.length,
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
                    : NULL};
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
                parts.page_reuse[5] += shown.carried_lines;
                parts.page_reuse[6] += child->page_semantics.taken_pieces;
                parts.page_reuse[7] += child->layout_continued;
                parts.stops[3] += shown.pending_taken_lines;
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
            }
            parts.plan_reuse[0] += child->layout.reuse_hits;
            parts.plan_reuse[1] += child->layout.reuse_misses;
            parts.plan_reuse[2] += child->layout.reuse_key_bytes;
            parts.plan_reuse[3] += child->layout.reuse_compare_bytes;
            parts.plan_reuse[4] += child->layout.reuse_probes;
            parts.plan_reuse[5] += child->layout.reuse_restacked;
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
                                                        &local);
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
            bool take = false;
            if (r == LITRYN_OK && range)
            {
                matches += exact;
                take = exact || (local.relocation_rank < nearest && !matches);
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
    parts.relocated = matches == 1 || (!matches && nearest != SIZE_MAX);
    parts.relocation_reveal = post && post->kind == LITRYN_AUTHORED_EDIT_POST_RESTORED;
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
            if (!piece[k].kind)
            {
                const litryn_section_unit *none = NULL;
                r = litryn_vector_append(&piece_units, &none, 1); /* Reserved. */
                continue;
            }
            const size_t at = piece[k].unit - 2; /* A packet piece's. */
            const size_t was = piece[k].unit >= 2 && at < units && kept_from ? kept_from[at] : 0;
            const litryn_publication_retention *painted =
                piece[k].unit < pending ? records : retention;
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
    if (r == LITRYN_OK && kept_units && p->reuse == LITRYN_PUBLICATION_REUSE_VERIFY)
    {
        r = verify_cold(p, identity, stories, &paging, &parts, limits, cap, &html, &pieces);
    }
    litryn_vector unit_reuse = {0};
    size_t *wire_from = NULL;
    bool *wire_pages = NULL;
    if (r == LITRYN_OK && retention && records != retention)
    {
        r = last_units(p->allocator, retention, records, kept_from, units, reused_pages,
                       inspection.pages, pending, &wire_from, &wire_pages);
    }
    litryn_vector page_units = {0};
    litryn_vector line_units = {0};
    const bool paint_mapped =
        r == LITRYN_OK && retention && cut &&
        paint_reuse(p->allocator, retention,
                    (retention->had_definitions ? 1 : 0) + retention->image_count, &cuts,
                    wire_pages ? wire_pages : reused_pages, paint_from, external_paint,
                    external_lengths, inspection.pages, &page_units, &line_units);
    if (r == LITRYN_OK && retention)
    {
        r = unit_reuse_map(&p->allocator, &html, &paging, paint_mapped ? &page_units : NULL,
                           paint_mapped ? &line_units : NULL, wire_from ? wire_from : kept_from,
                           fresh, packet_ends.length, retention->had_definitions,
                           retention->image_count, &retention->image_digests, &unit_reuse);
    }
    litryn_vector_destroy(&page_units);
    litryn_vector_destroy(&line_units);
    litryn_deallocate(p->allocator, wire_from, wire_from ? (units ? units : 1) * sizeof(size_t) : 0,
                      _Alignof(size_t));
    litryn_deallocate(p->allocator, wire_pages,
                      wire_pages ? (inspection.pages ? inspection.pages : 1) * sizeof(bool) : 0,
                      _Alignof(bool));
    if (r == LITRYN_OK && retention)
    {
        r = snapshot_reuse(p->allocator, retention, &html, &pieces, &made, unit_reuse.data,
                           unit_reuse.length);
    }
    litryn_vector_destroy(&made);
    litryn_vector_destroy(&source_ranges);
    litryn_vector_destroy(&source_list);
    litryn_vector_destroy(&cut_list);
    if (r == LITRYN_OK && retention)
    {
        litryn_vector_destroy(&p->unit_reuse);
        p->unit_reuse = unit_reuse;
        unit_reuse = (litryn_vector){0};
        p->reuse_base = retention->generation++;
        p->generation = retention->generation;
        retention->had_definitions = paging.definitions[1] > paging.definitions[0];
        /* Its digests, or none: a unit not found there is sent whole. */
        retention->image_count = image_units.length;
        litryn_vector_destroy(&retention->image_digests);
        if (litryn_vector_init(&retention->image_digests, retention->allocator, 1, 1) == LITRYN_OK)
        {
            for (size_t i = 0; i < image_units.length; ++i)
            {
                const litryn_text_svg_image_unit *u =
                    &((const litryn_text_svg_image_unit *)image_units.data)[i];
                if (litryn_vector_append(&retention->image_digests, u->digest, 32) != LITRYN_OK)
                {
                    litryn_vector_destroy(&retention->image_digests);
                    break;
                }
            }
        }
    }
    litryn_vector_destroy(&unit_reuse);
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
                         inspection.pages - paging.pending_pages, &next_paint_lines);
    }
    if (r == LITRYN_OK && retention)
    {
        retention_update(retention, scene.identity.resources, inspection.pages,
                         scene.identity.frame, &keys, key_ends.data, &frames,
                         frames_ends.length ? frames_ends.data : NULL, spans.data, svg.data,
                         paging.refer ? reused_pages : NULL, made_paint, html.data, pieces.data,
                         pieces.length, fresh, kept_from, &first_unit, units, records, pending);
        retention->html_length = html.length;
        retention_layout(retention, &p->children, &scene, &inspection);
        retention_definitions(retention, svg.data, &paging);
        retention_images(retention, p->scene, &image_units);
        retention->reused_definitions = paging.reused_definitions;
        litryn_vector_destroy(&retention->paint_lines);
        retention->paint_lines = next_paint_lines;
        next_paint_lines = (litryn_vector){0};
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
    if (kept_lengths)
    {
        litryn_deallocate(p->allocator, kept_lengths, old_units * sizeof(size_t), _Alignof(size_t));
    }
    if (line_from)
    {
        litryn_deallocate(p->allocator, line_from, inspection.lines * sizeof(size_t),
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
        litryn_vector_destroy(&p->html);
        pieces_release(&p->pieces, &p->piece_units, &p->held);
        p->html = html;
        p->pieces = pieces;
        p->piece_units = piece_units;
        p->held = held;
        report->phase = LITRYN_NATIVE_READY;
    }
    else
    {
        litryn_vector_destroy(&html);
        pieces_release(&pieces, &piece_units, &held);
    }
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

litryn_result litryn_native_publication_unit_reuse(const litryn_native_publication *p,
                                                   const size_t **map, size_t *count,
                                                   litryn_u64 *base, litryn_u64 *generation)
{
    if (!p || !map || !count || !base || !generation)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *map = p->unit_reuse.data;
    *count = p->unit_reuse.length;
    *base = p->reuse_base;
    *generation = p->generation;
    return LITRYN_OK;
}

void litryn_native_publication_release_html(litryn_native_publication *p)
{
    if (p)
    {
        litryn_vector_destroy(&p->html);
        pieces_release(&p->pieces, &p->piece_units, &p->held);
    }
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
