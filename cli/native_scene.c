#include "native_scene.h"
#include "effect_raster.h"
#include "icc.h"
#include "integer_ratio.h"
#include "library.h"
#include "math_mathml.h"
#include "native_publication.h"
#include "page_geometry.h"
#include "png_header.h"
#include "resource_digest.h"
#include "turn_map.h"
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result status_ = (x); \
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

typedef struct child
{
    bool retained; /* Bound to an earlier revision: geometry only, no authority. */
    const litryn_native_presentation *owner;
    litryn_text_display_view display;
    litryn_inspection_view inspection;
    litryn_native_edit_view edit;
    size_t components, targets, groups, reading;
    size_t region, cell, segment, inspection_segment;
} child;

/* Whether two displays draw the same glyphs: every draw's every field, read by value. */
static bool draws_same(const litryn_text_display_view *a, const litryn_text_display_view *b)
{
    size_t pa = 0;
    size_t pb = 0;
    for (size_t i = 0; i < a->draw_count; ++i)
    {
        const litryn_text_display_page_records *ra = litryn_text_display_seek(a, &pa, i, 1);
        const litryn_text_display_page_records *rb = litryn_text_display_seek(b, &pb, i, 1);
        const litryn_text_draw x = litryn_text_display_page_draw(ra, i - ra->first_draw);
        const litryn_text_draw y = litryn_text_display_page_draw(rb, i - rb->first_draw);
        const litryn_glyph_geometry_glyph *p = &x.geometry;
        const litryn_glyph_geometry_glyph *q = &y.geometry;
        if (x.style != y.style || p->face.value != q->face.value ||
            p->inline_origin != q->inline_origin || p->block_origin != q->block_origin ||
            p->inline_advance != q->inline_advance || p->block_advance != q->block_advance ||
            p->horizontal_scale_numerator != q->horizontal_scale_numerator ||
            p->horizontal_scale_denominator != q->horizontal_scale_denominator ||
            p->source_glyph != q->source_glyph || p->source_cluster != q->source_cluster ||
            p->page != q->page || p->line != q->line || p->cluster != q->cluster ||
            p->glyph != q->glyph)
        {
            return false;
        }
    }
    return true;
}

struct litryn_native_scene
{
    litryn_allocator caller, allocator;
    litryn_native_scene_limits limits;
    size_t live, peak, visits, records;
    bool limited;
    bool evaluated_semantics;
    size_t evaluated_issues;
    litryn_inspection_identity identity;
    litryn_vector children, lines, cells, graphics, images;
    /* scene_bent: the turned cells taken (take_cells), by their number among the scene's cells. */
    litryn_vector bent;
    litryn_vector paths; /* The graph's resolved geometry: paint records outlive the graph. */
    /* Each placed SVG's window rectangle, one per painting (a decoration's image paints on every
     * page): blocks of WINDOW_BLOCK rectangles that never move, so records may point into them. */
    litryn_vector windows; /* litryn_path_segment *, one per block */
    size_t window_used;    /* rectangles used in the last block */
    /* Each shadow's and glow's pixels (effect_block *), which image records point into: the
     * scene's own, or shared with the effect cache. */
    litryn_vector effects;
    /* Each hard copy of a group's text (text_copies): one litryn_vector of litryn_path_segment
     * per copy, never grown once made, which its records point into. */
    litryn_vector outlines;
    litryn_effect_cache *effect_cache; /* Borrowed while the scene is built; NULL for none. */
    bool effect_verify;
    litryn_native_scene_refusal *refusal; /* The caller's, while the scene is built; or NULL. */
    /* Children in reading order: the graph's own stories by the semantic index's order, then
     * repeated furniture, which nothing reads as the document's text. */
    size_t *reading; /* One per child, allocated with the scene (ROADMAP D11: no table). */
    bool *furniture;
    size_t reading_count;
    /* Each page's bleed and media reach by edge in layout units (litryn_text_svg_page_extent), for
     * proofs and PDF; bleed_status keeps a conversion's refusal for them alone, as other output
     * has no bleed. */
    litryn_vector bleed;
    litryn_result bleed_status;
    /* Each page's place in its spread for the editor's fragment (litryn_text_svg_spread_page);
     * empty when no page is in a spread. */
    litryn_vector spreads;
    /* `\document(paper:)`, which the editor's fragment paints under each page. */
    bool paper_set;
    litryn_u32 paper_rgb;
    /* The document's identity, copied from the graph for PDF (title, author, description,
     * keywords): offsets into `identity`. */
    litryn_vector document_identity;
    size_t identity_at[4], identity_length[4];
    litryn_vector page_labels; /* litryn_text_svg_page_label, one per page. */
    /* The document's spot inks and its CMYK profile's bytes, copied from the graph and its bank
     * for PDF (LANGUAGE_12 §5); an empty profile is device CMYK. */
    litryn_vector spots, cmyk_profile;
    litryn_native_inspection *inspection;
    litryn_native_edit *interaction;
    /* One story laid out in its own order: these are that story's own, borrowed (see assemble). */
    bool borrowed;
};

/* A turned cell taken into the scene and its bend (STATUS "Text on a path"). */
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

static litryn_result charge(litryn_native_scene *s, size_t count)
{
    if (count > s->limits.visits - s->visits)
    {
        return LITRYN_ERROR_LIMIT;
    }
    s->visits += count;
    return LITRYN_OK;
}

static litryn_result records(litryn_native_scene *s, size_t count, size_t *total)
{
    if (count > s->limits.records - s->records || count > SIZE_MAX - *total)
    {
        return LITRYN_ERROR_LIMIT;
    }
    s->records += count;
    *total += count;
    return LITRYN_OK;
}

static bool identity(litryn_inspection_identity a, litryn_inspection_identity b)
{
    return a.frame == b.frame && a.evaluation == b.evaluation && a.resources == b.resources &&
           a.source == b.source && a.revision == b.revision && a.source_length == b.source_length;
}

static litryn_result
child_check(const litryn_source *source, const litryn_authored_result *authored,
            const litryn_publishing *publishing, const litryn_publishing_view *model, size_t story,
            litryn_u64 publication, const litryn_native_presentation *p, bool retained, child *out)
{
    REQUIRE(p && p->frame && p->inspection && p->interaction.geometry);
    child c = {.owner = p};
    litryn_inspection_work work;
    litryn_evaluated_snapshot semantic;
    litryn_authored_handle body = litryn_authored_handle_null();
    TRY(litryn_publishing_bind(publishing, source, model->source_id, authored, story, &body));
    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &c.display));
    TRY(litryn_evaluated_get(litryn_render_frame_semantics(p->frame), &semantic));
    TRY(litryn_native_inspection_get(p->inspection, &c.inspection, &work));
    TRY(litryn_native_edit_get(p->interaction.geometry, &c.edit));
    const litryn_inspection_identity expected = {publication,
                                                 c.display.resource_namespace,
                                                 semantic.identity.evaluation,
                                                 model->source_id.value,
                                                 model->revision,
                                                 litryn_source_length(source)};
    /* A retained story was bound to an earlier revision. Its dependencies were proved equal, its
     * geometry serves paint and hit tests, and it grants nothing until it is made current. */
    c.retained = retained;
    if (retained)
    {
        REQUIRE(identity(c.inspection.identity, c.edit.identity));
    }
    else if (!identity(c.inspection.identity, expected) || !identity(c.edit.identity, expected) ||
             semantic.identity.publication != publication || c.display.publication != publication ||
             semantic.identity.source_id.value != model->source_id.value ||
             semantic.identity.revision != model->revision ||
             semantic.identity.source_length != expected.source_length ||
             semantic.story_source != source || semantic.story_authored != authored ||
             !litryn_authored_handle_equal(semantic.story_content, body) ||
             p->edits.story_source != source || p->edits.story_authored != authored ||
             !litryn_authored_handle_equal(p->edits.story_content, body) ||
             p->edits.view != litryn_render_frame_semantics(p->frame))
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    REQUIRE(c.display.framed && c.inspection.framed && c.edit.framed &&
            c.display.page_count == model->page_count && c.inspection.pages == model->page_count &&
            c.edit.pages == model->page_count && c.display.line_count == c.inspection.lines &&
            c.edit.lines == c.inspection.lines &&
            c.display.cluster_count == c.inspection.clusters &&
            c.edit.clusters == c.inspection.clusters &&
            c.edit.targets == c.inspection.edit_target_count &&
            c.edit.targets == p->edits.targets.length && c.edit.count <= SIZE_MAX / 2 &&
            p->interaction.stop_count == 2 * c.edit.count &&
            (!c.display.line_count || c.display.line_frames));
    *out = c;
    return LITRYN_OK;
}

/* The box a gradient colour of a frame's text spans (LANGUAGE_12 §12 "a gradient spans its object's
 * bounding box"; the text's object is the frame it stands in, as InDesign spans a text frame):
 * the frame's box materialized as its own paint's rectangle is, or a shaped frame's outline
 * bounds where they stand, so the frame's gradient fill and its text's share one span. */
static litryn_result frame_gradient_box(const litryn_publishing_frame *f, litryn_layout_unit out[4])
{
    litryn_publishing_graphic g = {.kind = LITRYN_PUBLISHING_RECTANGLE, .shape = SIZE_MAX};
    memcpy(g.lengths, f->lengths, 4 * sizeof(*g.lengths));
    if (f->shaped)
    {
        const litryn_quantity_length one = {.absolute = {1, 1, false}, .em = {0, 1, false}};
        g.lengths[LITRYN_PUBLISHING_WIDTH] = g.lengths[LITRYN_PUBLISHING_HEIGHT] = one;
    }
    litryn_publishing_graphic_box box;
    if (litryn_publishing_graphic_materialize(&g, &box) != LITRYN_OK)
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

static bool line_less(const litryn_native_scene_line *a, const litryn_native_scene_line *b,
                      const child *children, const litryn_publishing_view *model)
{
    const litryn_publishing_frame *x =
        &model->frames[children[a->owner.story].display.line_frames[a->owner.local]];
    const litryn_publishing_frame *y =
        &model->frames[children[b->owner.story].display.line_frames[b->owner.local]];
    if (x->page != y->page)
    {
        return x->page < y->page;
    }
    if (x->paint != y->paint)
    {
        return x->paint < y->paint;
    }
    return a->owner.local < b->owner.local;
}

static litryn_result sift(litryn_native_scene *s, const litryn_publishing_view *model, size_t root,
                          size_t count)
{
    litryn_native_scene_line *lines = s->lines.data;
    while (root < count / 2)
    {
        TRY(charge(s, 2));
        size_t at = 2 * root + 1;
        if (at + 1 < count && line_less(&lines[at], &lines[at + 1], s->children.data, model))
        {
            ++at;
        }
        if (!line_less(&lines[root], &lines[at], s->children.data, model))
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

/* Page and flattened tree position: the whole paint order of an object. A declared row of a
 * flow body has no page (SIZE_MAX); its copies paint. */
static void object_key(const litryn_publishing_view *model, size_t i, size_t *page, unsigned *paint)
{
    if (i < model->graphic_count)
    {
        *page = model->graphics[i].page;
        *paint = model->graphics[i].paint;
        return;
    }
    i -= model->graphic_count;
    *page = model->images[i].page;
    *paint = model->images[i].paint;
}

/* One paint list being assembled. Records go in stream order; `before` is the text line they
 * precede, and `source` numbers paints that have no row of their own on a page. */
typedef struct paint_stream
{
    litryn_native_scene *s;
    const litryn_publishing_view *model;
    litryn_raster_image *const *resources;
    size_t resource_count;
    const litryn_path_segment *paths; /* The scene's copy of the graph's table. */
    size_t page, before, next_source;
    unsigned masks;    /* Mask definitions on this page, so far. */
    bool figure;       /* What is added now paints a story's figure. */
    bool non_printing; /* What is added now is on a non-printing layer: shown, never output. */
    bool boxes;        /* Some story has a paragraph box (LANGUAGE_12 §6) or a table (§8). */
    size_t frame;      /* The paint position plus one of the frame whose own paint is added now. */
    /* The records of the scopes and mask definitions open now, innermost last; for a mask
     * definition, the map of the scope it masks, whose coordinates its body paints in. */
    size_t open[4 * LITRYN_PUBLISHING_GROUP_DEPTH + 8];
    litryn_affine mask_maps[4 * LITRYN_PUBLISHING_GROUP_DEPTH + 8];
    unsigned open_count;
    /* While collect_figures paints a figure set in text: the product of the scopes open where its
     * records will stand in the sorted stream (figure_scopes), which this stream has closed, and
     * whether a mask's body is among them. */
    litryn_affine figure_map;
    bool figure_masked;
    /* The shaded group open now, if any (a shaded group holds no other): its effects' image
     * records, waiting for its content, and its inner scope's record. */
    size_t shade_images[LITRYN_PUBLISHING_SHADES + 1], shade_inner; /* The last a feather's. */
    bool shading;
    const litryn_publishing_effect *shade_effect; /* Its effects, while `shading`. */
    /* A shaded group drawn in page space (litryn_publishing_effect.shade_device): the map from
     * its parent's coordinates to the page, the product of the scopes open around it. */
    bool shade_device;
    litryn_affine shade_map;
    /* The refusal paint makes at the group open now, if any (open_group's, which only
     * close_group's reports). */
    litryn_publishing_hint shade_refused;
    /* The effects' pixels on page `pixels_page` so far (LITRYN_EFFECT_PAGE_PIXELS). */
    litryn_u64 page_pixels;
    size_t pixels_page;
} paint_stream;

/* A blend composites into what lies beneath up to the nearest isolated group. SVG isolates a
 * clipped group, PDF a transparency group only: so the nearest clipped scope within the same
 * transparency group becomes one (litryn_text_svg_scope.isolated). */
static void isolate_blend(paint_stream *t)
{
    litryn_text_svg_graphic *records = t->s->graphics.data;
    for (unsigned k = t->open_count; k-- > 0;)
    {
        litryn_text_svg_scope *outer = &records[t->open[k]].scope;
        if (records[t->open[k]].op == LITRYN_TEXT_SVG_MASK_OPEN || outer->mask || outer->blend ||
            outer->isolated || outer->opacity != LITRYN_AFFINE_ONE)
        {
            return;
        }
        if (outer->clipped)
        {
            outer->isolated = true;
            return;
        }
    }
}

static litryn_result stream_add(paint_stream *t, const litryn_text_svg_graphic *paint)
{
    litryn_native_scene *s = t->s;
    size_t counted = 0;
    TRY(records(s, 1, &counted));
    litryn_text_svg_graphic stamped = *paint;
    stamped.figure = t->figure;
    stamped.omitted = t->non_printing;
    stamped.frame = t->frame;
    if (paint->op == LITRYN_TEXT_SVG_CLOSE || paint->op == LITRYN_TEXT_SVG_MASK_CLOSE)
    {
        REQUIRE(t->open_count);
        --t->open_count;
    }
    else if (paint->op == LITRYN_TEXT_SVG_OPEN || paint->op == LITRYN_TEXT_SVG_MASK_OPEN)
    {
        if (paint->op == LITRYN_TEXT_SVG_OPEN && paint->scope.blend)
        {
            isolate_blend(t);
        }
        REQUIRE(t->open_count < sizeof(t->open) / sizeof(t->open[0]));
        t->open[t->open_count++] = s->graphics.length;
    }
    return litryn_vector_append(&s->graphics, &stamped, 1);
}

static litryn_result stream_op(paint_stream *t, litryn_text_svg_op op,
                               const litryn_text_svg_scope *scope)
{
    litryn_text_svg_graphic paint = {
        .op = op, .source = 0, .page = t->page, .before_line = t->before};
    if (scope)
    {
        paint.scope = *scope;
    }
    return stream_add(t, &paint);
}

#if LITRYN_NATIVE_RASTER
static litryn_result bank_image(paint_stream *t, const unsigned char *digest,
                                litryn_raster_image **selected, litryn_raster_view *resource)
{
    *selected = NULL;
    for (size_t at = 0; at < t->resource_count; ++at)
    {
        TRY(charge(t->s, 1));
        REQUIRE(t->resources[at]);
        const litryn_raster_view candidate = litryn_raster_image_view(t->resources[at]);
        if (!memcmp(candidate.digest, digest, 32))
        {
            REQUIRE(!*selected); /* Duplicate bank identity is ambiguous, even if equal. */
            *selected = t->resources[at];
            *resource = candidate;
        }
    }
    REQUIRE(*selected);
    return LITRYN_OK;
}

/* An image record's file: its owner's bytes and pixels, and for a PDF the page and box its row
 * shows and the last segment of the path it names (what the preview's box says). */
static void image_record(litryn_text_svg_image *out, const litryn_raster_view *resource,
                         const litryn_publishing_resource *row)
{
    out->encoded = resource->encoded;
    out->bytes = resource->image_bytes;
    out->rgba = resource->rgba;
    out->pixel_bytes = resource->bytes;
    out->width = resource->width;
    out->height = resource->height;
    out->format = resource->format == LITRYN_RASTER_JPEG   ? LITRYN_TEXT_SVG_JPEG
                  : resource->format == LITRYN_RASTER_PDF  ? LITRYN_TEXT_SVG_PDF
                  : resource->format == LITRYN_RASTER_SVG  ? LITRYN_TEXT_SVG_DRAWING
                  : resource->format == LITRYN_RASTER_TIFF ? LITRYN_TEXT_SVG_TIFF
                                                           : LITRYN_TEXT_SVG_PNG;
    out->preview = resource->preview;
    out->preview_bytes = resource->preview_bytes;
    out->opaque = resource->opaque;
    out->inverted = resource->inverted;
    out->components = resource->components;
    out->rgb = resource->format == LITRYN_RASTER_JPEG && resource->colour == LITRYN_JPEG_RGB;
    out->colour = resource->image_colour;
    memcpy(out->digest, resource->digest, sizeof(resource->digest));
    if (resource->format == LITRYN_RASTER_PDF)
    {
        out->pdf_page = row->pdf_page ? row->pdf_page : 1;
        out->pdf_box = row->pdf_box;
        const char *slash = strrchr(row->path, '/');
        const char *name = slash ? slash + 1 : row->path;
        size_t n = strlen(name);
        n = n < sizeof(out->name) ? n : sizeof(out->name) - 1;
        memcpy(out->name, name, n);
        out->name[n] = 0;
    }
}

/* A placed SVG as native paint: a scope clipping to its window, then one mapping the drawing's
 * user units through its viewport onto the image's rectangle, then its items, every record the
 * image's `source`. `clip` and `image` are the
 * image's window and rectangle on the page. */
enum
{
    WINDOW_BLOCK = 64
};

/* Room for one window rectangle (five segments) that stays where it is for the scene's life. */
static litryn_result window_rectangle(litryn_native_scene *s, litryn_path_segment **out)
{
    if (!s->windows.length || s->window_used == WINDOW_BLOCK)
    {
        TRY(litryn_vector_reserve(&s->windows, s->windows.length + 1));
        void *block = NULL;
        TRY(litryn_allocate(s->allocator, WINDOW_BLOCK * 5 * sizeof(litryn_path_segment),
                            _Alignof(litryn_path_segment), &block));
        litryn_path_segment *kept = block;
        const litryn_result appended = litryn_vector_append(&s->windows, &kept, 1);
        if (appended != LITRYN_OK)
        {
            litryn_deallocate(s->allocator, block, WINDOW_BLOCK * 5 * sizeof(litryn_path_segment),
                              _Alignof(litryn_path_segment));
            return appended;
        }
        s->window_used = 0;
    }
    litryn_path_segment *const *blocks = s->windows.data;
    *out = blocks[s->windows.length - 1] + 5 * s->window_used++;
    return LITRYN_OK;
}

/* A placed SVG as native paint (above); in a document with a CMYK profile, its fills and strokes
 * in exactly #000 (an unset fill among them) print as K100. */
static litryn_result paint_drawing(paint_stream *t, const litryn_svg_drawing *d,
                                   const litryn_layout_unit clip[4],
                                   const litryn_layout_unit image[4], size_t source)
{
    REQUIRE(d && clip[2] > clip[0] && clip[3] > clip[1] && image[2] > image[0] &&
            image[3] > image[1]);
    /* The window, in page units, kept for the scene's life. */
    litryn_path_segment *kept = NULL;
    TRY(window_rectangle(t->s, &kept));
    TRY(litryn_path_rectangle_segments(clip[0], clip[1], clip[2], clip[3], kept));
    const litryn_text_svg_scope outer = {.matrix = litryn_affine_identity(),
                                         .opacity = LITRYN_AFFINE_ONE,
                                         .clipped = true,
                                         .clip = kept,
                                         .clip_count = 5};
    TRY(stream_op(t, LITRYN_TEXT_SVG_OPEN, &outer));
    /* User units onto the page: the viewport's unit square onto the image's rectangle. */
    litryn_text_svg_scope inner = {.opacity = LITRYN_AFFINE_ONE};
    TRY(litryn_svg_placement(d, image, &inner.matrix));
    TRY(stream_op(t, LITRYN_TEXT_SVG_OPEN, &inner));
    const bool k100 = t->model->cmyk_profile[0] != 0;
    for (size_t k = 0; k < d->item_count; ++k)
    {
        TRY(charge(t->s, 1));
        const litryn_svg_item *it = &d->items[k];
        if (it->kind == LITRYN_SVG_OPEN)
        {
            const litryn_text_svg_scope scope = {
                .matrix = it->matrix,
                .opacity = it->opacity,
                .clipped = it->clip_count != 0,
                .clip = it->clip_count ? d->segments + it->clip_first : NULL,
                .clip_count = it->clip_count,
                .clip_even_odd = it->clip_even_odd};
            TRY(stream_op(t, LITRYN_TEXT_SVG_OPEN, &scope));
            continue;
        }
        if (it->kind == LITRYN_SVG_CLOSE)
        {
            TRY(stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL));
            continue;
        }
        litryn_text_svg_graphic paint = {.source = source,
                                         .page = t->page,
                                         .before_line = t->before,
                                         .path = d->segments + it->first,
                                         .path_count = it->count};
        litryn_layout_unit extent[4];
        REQUIRE(litryn_path_bounds(paint.path, paint.path_count, extent));
        paint.right = extent[2];
        paint.bottom = extent[3];
        for (size_t c = 0; c < 3; ++c)
        {
            paint.rgb[c] = it->rgb[c];
        }
        if (k100 && !it->gradient.count && !it->rgb[0] && !it->rgb[1] && !it->rgb[2])
        {
            /* Exactly black in a document with a CMYK profile prints as the page's black, K100,
             * so lines and outlined labels are not four-colour black; its preview is the same. */
            paint.ink = (litryn_ink){.space = LITRYN_INK_CMYK, .value = {0, 0, 0, LITRYN_INK_ONE}};
        }
        if (it->kind == LITRYN_SVG_STROKE)
        {
            paint.outlined = true;
            paint.stroke = it->width;
            paint.cap = it->cap;
            paint.join = it->join;
            paint.miter = it->miter;
            REQUIRE(it->dash_count <= LITRYN_TEXT_SVG_DASHES);
            paint.dash_count = it->dash_count;
            for (size_t c = 0; c < it->dash_count; ++c)
            {
                paint.dash[c] = it->dash[c];
            }
        }
        else
        {
            paint.even_odd = it->even_odd;
            const litryn_svg_gradient *g = &it->gradient;
            REQUIRE(g->count <= LITRYN_TEXT_SVG_GRADIENT_STOPS);
            paint.gradient.count = g->count;
            paint.gradient.radial = g->radial;
            paint.gradient.placed = g->count != 0;
            paint.gradient.angle_denominator = 1;
            memcpy(paint.gradient.geometry, g->geometry, sizeof(g->geometry));
            for (size_t c = 0; c < g->count; ++c)
            {
                for (size_t i = 0; i < 3; ++i)
                {
                    paint.gradient.rgb[c][i] = g->rgb[c][i];
                }
                paint.gradient.at_numerator[c] = g->at_numerator[c];
                paint.gradient.at_denominator[c] = g->at_denominator[c];
            }
        }
        TRY(stream_add(t, &paint));
    }
    TRY(stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL));
    return stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL);
}

static litryn_result paint_image(paint_stream *t, const litryn_publishing_image *g, size_t source)
{
    const litryn_publishing_view *model = t->model;
    litryn_raster_image *selected;
    litryn_raster_view resource = {0};
    TRY(bank_image(t, g->digest, &selected, &resource));
    REQUIRE(g->resource < model->resource_count);
    litryn_publishing_image_box box;
    TRY(litryn_publishing_image_materialize(g, &model->resources[g->resource], &box));
    litryn_text_svg_graphic paint = {.source = source,
                                     .page = t->page,
                                     .before_line = t->before,
                                     .left = box.frame[0],
                                     .top = box.frame[1],
                                     .right = box.frame[2],
                                     .bottom = box.frame[3]};
    image_record(&paint.image, &resource, &model->resources[g->resource]);
    memcpy(paint.image.clip, box.clip, sizeof(box.clip));
    memcpy(paint.image.image, box.image, sizeof(box.image));
    TRY(litryn_raster_image_retain(selected));
    const litryn_result retained = litryn_vector_append(&t->s->images, &selected, 1);
    if (retained != LITRYN_OK)
    {
        litryn_raster_image_destroy(selected);
        return retained;
    }
    /* A placed SVG: its place, then its drawing. */
    TRY(stream_add(t, &paint));
    return resource.format == LITRYN_RASTER_SVG
               ? paint_drawing(t, resource.drawing, box.clip, box.image, source)
               : LITRYN_OK;
}
#endif

/* A stroke's line on its paint record (LANGUAGE_12 §5): caps, joins, alignment and dashes, each
 * dash materialized once, an odd pattern written twice as PDF and SVG both repeat it. */
static litryn_result line_style(const litryn_line_value *l, litryn_text_svg_graphic *paint)
{
    paint->cap = l->cap;
    paint->join = l->join;
    paint->align = l->align;
    const size_t n = l->dash_count;
    REQUIRE(n <= LITRYN_LINE_DASHES && 2 * LITRYN_LINE_DASHES <= LITRYN_TEXT_SVG_DASHES);
    for (size_t k = 0; k < n; ++k)
    {
        TRY(litryn_layout_from_length(l->dash[k], &paint->dash[k]));
        REQUIRE(paint->dash[k] > 0);
        paint->dash[n + k] = paint->dash[k];
    }
    paint->dash_count = n % 2 ? 2 * n : n;
    return LITRYN_OK;
}

static litryn_result stroke_style(const litryn_publishing_graphic *g,
                                  litryn_text_svg_graphic *paint)
{
    return line_style(&g->line, paint);
}

/* Where an open outline starts or ends, and the way it goes on there, away from the outline: the
 * first point that differs from its end, read inward. False when every point is its end. */
static bool outline_end(const litryn_path_segment *s, size_t count, bool end, int64_t at[2],
                        int64_t away[2])
{
    static const size_t points[] = {1, 1, 2, 3, 0};
    if (!count)
    {
        return false;
    }
    if (!end)
    {
        at[0] = s[0].x[0];
        at[1] = s[0].y[0];
        for (size_t i = 1; i < count && s[i].verb != LITRYN_PATH_MOVE; ++i)
        {
            for (size_t k = 0; k < points[s[i].verb]; ++k)
            {
                if (s[i].x[k] != at[0] || s[i].y[k] != at[1])
                {
                    away[0] = at[0] - s[i].x[k];
                    away[1] = at[1] - s[i].y[k];
                    return true;
                }
            }
        }
        return false;
    }
    const litryn_path_segment *last = &s[count - 1];
    if (!points[last->verb])
    {
        return false;
    }
    at[0] = last->x[points[last->verb] - 1];
    at[1] = last->y[points[last->verb] - 1];
    for (size_t i = count; i-- > 0;)
    {
        for (size_t k = points[s[i].verb]; k-- > 0;)
        {
            if (s[i].x[k] != at[0] || s[i].y[k] != at[1])
            {
                away[0] = at[0] - s[i].x[k];
                away[1] = at[1] - s[i].y[k];
                return true;
            }
        }
        if (s[i].verb == LITRYN_PATH_MOVE)
        {
            break;
        }
    }
    return false;
}

/* An arrowhead (LANGUAGE_12 §5), filled in its stroke's paint after it: one more record of the
 * same shape, its outline held relative to its own extent's corner. */
static litryn_result paint_head(paint_stream *t, const litryn_text_svg_graphic *stroke,
                                unsigned kind, const int64_t at[2], const int64_t away[2])
{
    litryn_path_segment s[6];
    size_t count = 0;
    TRY(litryn_path_head(kind, at[0], at[1], away[0], away[1], stroke->stroke, s, &count));
    int64_t extent[4];
    REQUIRE(litryn_path_bounds(s, count, extent));
    if (extent[0] >= extent[2] || extent[1] >= extent[3])
    {
        return LITRYN_OK; /* Too fine to paint. */
    }
    litryn_text_svg_graphic head = {.source = stroke->source,
                                    .page = stroke->page,
                                    .before_line = stroke->before_line,
                                    .left = extent[0],
                                    .top = extent[1],
                                    .right = extent[2],
                                    .bottom = extent[3],
                                    .outline_count = count,
                                    .head = true};
    memcpy(head.rgb, stroke->rgb, sizeof(head.rgb));
    head.ink = stroke->ink;
    head.overprint = stroke->overprint;
    head.gradient = stroke->gradient;
    if (head.gradient.count)
    {
        /* Its stroke's gradient, the same span, relative to its own corner. */
        const int64_t dx = stroke->left - head.left, dy = stroke->top - head.top;
        head.gradient.geometry[0] += dx;
        head.gradient.geometry[1] += dy;
        if (!head.gradient.radial)
        {
            head.gradient.geometry[2] += dx;
            head.gradient.geometry[3] += dy;
        }
    }
    static const size_t points[] = {1, 1, 2, 3, 0};
    for (size_t i = 0; i < count; ++i)
    {
        head.outline[i] = (litryn_path_segment){.verb = s[i].verb};
        for (size_t k = 0; k < points[s[i].verb]; ++k)
        {
            head.outline[i].x[k] = s[i].x[k] - extent[0];
            head.outline[i].y[k] = s[i].y[k] - extent[1];
        }
    }
    return stream_add(t, &head);
}

/* A stroke's record, beneath its shape's fill when aligned outside it (where it never meets the
 * fill, and a fill covers any part of an outline drawn over itself), else over it; then its
 * arrowheads. */
static litryn_result paint_stroke(paint_stream *t, const litryn_publishing_graphic *g,
                                  const litryn_text_svg_graphic *fill, bool filled,
                                  const litryn_text_svg_graphic *stroke)
{
    if (filled && g->line.align == LITRYN_LINE_ALIGN_OUTSIDE)
    {
        TRY(stream_add(t, stroke));
        return stream_add(t, fill);
    }
    if (filled)
    {
        TRY(stream_add(t, fill));
    }
    return stream_add(t, stroke);
}

static litryn_result paint_shape(paint_stream *t, const litryn_publishing_graphic *g, size_t source,
                                 const litryn_publishing_stroke_edges *edges);

/* Whether two edges' strokes paint alike: paint, width, line and alignment. */
static bool edges_alike(const litryn_text_svg_graphic *a, const litryn_text_svg_graphic *b,
                        const litryn_line_value *la, const litryn_line_value *lb)
{
    if (a->stroke != b->stroke || memcmp(a->rgb, b->rgb, sizeof(a->rgb)) ||
        !litryn_ink_equal(&a->ink, &b->ink) || a->cap != b->cap || a->join != b->join ||
        la->align != lb->align || a->dash_count != b->dash_count)
    {
        return false;
    }
    for (size_t k = 0; k < a->dash_count; ++k)
    {
        if (a->dash[k] != b->dash[k])
        {
            return false;
        }
    }
    return true;
}

/* Corner `c` (0 top-left, clockwise) of a box `width` by `height` at the origin, rounded by
 * `radius`, on an edge's line `shift` into the box (LANGUAGE_12 §5): the arc about the corner's
 * centre whose radius is the corner's less the shift. *arc false when that radius is not positive:
 * the line meets the corner's diagonal at `at`. Else `at` is where the arc starts, clockwise,
 * `whole` is the arc and `halves` it split at the diagonal (litryn_path_corner_arc). */
static litryn_result edge_corner(litryn_layout_unit width, litryn_layout_unit height,
                                 litryn_layout_unit radius, size_t c, litryn_layout_unit shift,
                                 bool *arc, litryn_layout_unit at[2], litryn_path_segment *whole,
                                 litryn_path_segment halves[2])
{
    static const int inward[4][2] = {{1, 1}, {-1, 1}, {-1, -1}, {1, -1}};
    static const int start[4][2] = {{-1, 0}, {0, -1}, {1, 0}, {0, 1}};
    const litryn_layout_unit corner[2] = {c == 1 || c == 2 ? width : 0, c >= 2 ? height : 0};
    const litryn_layout_unit on = radius - shift;
    *arc = on > 0;
    if (!*arc)
    {
        at[0] = corner[0] + shift * inward[c][0];
        at[1] = corner[1] + shift * inward[c][1];
        return LITRYN_OK;
    }
    const litryn_layout_unit centre[2] = {corner[0] + radius * inward[c][0],
                                          corner[1] + radius * inward[c][1]};
    at[0] = centre[0] + on * start[c][0];
    at[1] = centre[1] + on * start[c][1];
    TRY(litryn_path_corner_arc(centre[0], centre[1], on, (unsigned)c, false, whole));
    return litryn_path_corner_arc(centre[0], centre[1], on, (unsigned)c, true, halves);
}

/* Append to a run a line to x, y, unless its pen is there. */
static litryn_result run_line(litryn_text_svg_graphic *run, litryn_layout_unit x,
                              litryn_layout_unit y)
{
    const litryn_path_segment *last = &run->outline[run->outline_count - 1];
    const size_t end = last->verb == LITRYN_PATH_CUBIC ? 2 : 0;
    if (last->x[end] == x && last->y[end] == y)
    {
        return LITRYN_OK;
    }
    REQUIRE(run->outline_count < LITRYN_TEXT_SVG_OUTLINE);
    run->outline[run->outline_count++] =
        (litryn_path_segment){.verb = LITRYN_PATH_LINE, .x = {x}, .y = {y}};
    return LITRYN_OK;
}

static litryn_result run_curve(litryn_text_svg_graphic *run, const litryn_path_segment *curve)
{
    REQUIRE(run->outline_count < LITRYN_TEXT_SVG_OUTLINE);
    run->outline[run->outline_count++] = *curve;
    return LITRYN_OK;
}

/* A box stroked by edge (LANGUAGE_12 §5, §12), its fill `paint` first. Its edges, clockwise from
 * the top, are drawn in runs: each the longest stretch of neighbouring edges whose strokes paint
 * alike, one open outline along the edges' own lines (each aligned by moving it half its width),
 * meeting at their corners with the run's join, its free ends taking its cap; runs are painted in
 * the order of their first edges. At a rounded corner an edge's line runs on along the corner's
 * arc, about its centre, its radius less the line's shift into the box: a run turns the whole
 * arc, and a run's end stops at the arc's middle, on the corner's diagonal, so two runs meet
 * there; where that radius is not positive the line meets the diagonal instead, as a square
 * corner's lines meet. Four edges alike are the box stroked by that one line, painted exactly as
 * it is. */
static litryn_result paint_edges(paint_stream *t, const litryn_publishing_graphic *g,
                                 const litryn_text_svg_graphic *paint, bool filled,
                                 const litryn_publishing_graphic_box *box,
                                 const litryn_publishing_stroke_edges *edges)
{
    litryn_publishing_edge_box at;
    TRY(litryn_publishing_edges_materialize(g, edges, &at));
    litryn_text_svg_graphic stroke[4];
    for (size_t k = 0; k < 4; ++k)
    {
        const litryn_line_value *l = &edges->edge[k].line;
        stroke[k] = *paint;
        stroke[k].outlined = true;
        stroke[k].stroke = at.stroke[k];
        stroke[k].rgb[0] = l->rgb >> 16 & 0xffu;
        stroke[k].rgb[1] = l->rgb >> 8 & 0xffu;
        stroke[k].rgb[2] = l->rgb & 0xffu;
        stroke[k].ink = l->ink;
        stroke[k].overprint = (g->overprint & LITRYN_PUBLISHING_STROKED) != 0;
        stroke[k].gradient = (litryn_text_svg_gradient){0};
        stroke[k].outline_count = 0;
        TRY(line_style(l, &stroke[k]));
        stroke[k].align = 0; /* Its line is moved instead. */
    }
    bool alike[4]; /* alike[k]: edge k and the next both paint, alike. */
    for (size_t k = 0; k < 4; ++k)
    {
        const size_t next = (k + 1) % 4;
        alike[k] =
            (at.painted >> k & 1u) && (at.painted >> next & 1u) &&
            edges_alike(&stroke[k], &stroke[next], &edges->edge[k].line, &edges->edge[next].line);
    }
    if (alike[0] && alike[1] && alike[2] && alike[3])
    {
        litryn_publishing_graphic whole = *g;
        whole.edges = 0;
        whole.line = edges->edge[0].line;
        whole.lengths[4] = edges->edge[0].line.width;
        memcpy(whole.stroke_rgb, stroke[0].rgb, sizeof(whole.stroke_rgb));
        whole.stroke_ink = stroke[0].ink;
        return paint_shape(t, &whole, paint->source, NULL);
    }
    if (filled)
    {
        TRY(stream_add(t, paint));
    }
    /* Where each edge starts and ends, and the corner after it, on the edges' own lines. */
    const litryn_layout_unit l = box->left, r = box->right, top = box->top, b = box->bottom;
    const litryn_layout_unit starts[4][2] = {
        {l, at.at[0]}, {at.at[1], top}, {r, at.at[2]}, {at.at[3], b}};
    const litryn_layout_unit ends[4][2] = {
        {r, at.at[0]}, {at.at[1], b}, {l, at.at[2]}, {at.at[3], top}};
    const litryn_layout_unit corners[4][2] = {
        {at.at[1], at.at[0]}, {at.at[1], at.at[2]}, {at.at[3], at.at[2]}, {at.at[3], at.at[0]}};
    /* Each edge's line's shift into the box (negative: out of it). */
    const litryn_layout_unit shift[4] = {at.at[0] - top, r - at.at[1], b - at.at[2], at.at[3] - l};
    for (size_t first = 0; first < 4; ++first)
    {
        if (!(at.painted >> first & 1u) || alike[(first + 3) % 4])
        {
            continue; /* Paints nothing, or continues the run before it. */
        }
        litryn_text_svg_graphic run = stroke[first];
        size_t k = first;
        bool arc = false;
        litryn_layout_unit point[2];
        litryn_path_segment whole, halves[2];
        if (box->corner[k])
        {
            /* From the corner before it: the second half of its arc, or its diagonal. */
            TRY(edge_corner(r - l, b - top, box->corner[k], k, shift[k], &arc, point, &whole,
                            halves));
            run.outline[run.outline_count++] =
                (litryn_path_segment){.verb = LITRYN_PATH_MOVE,
                                      .x = {arc ? halves[0].x[2] : point[0]},
                                      .y = {arc ? halves[0].y[2] : point[1]}};
            if (arc)
            {
                TRY(run_curve(&run, &halves[1]));
            }
        }
        else
        {
            run.outline[run.outline_count++] = (litryn_path_segment){
                .verb = LITRYN_PATH_MOVE, .x = {starts[k][0] - l}, .y = {starts[k][1] - top}};
        }
        for (;; k = (k + 1) % 4)
        {
            const size_t c = (k + 1) % 4;
            if (!box->corner[c])
            {
                const litryn_layout_unit *to = alike[k] ? corners[k] : ends[k];
                TRY(run_line(&run, to[0] - l, to[1] - top));
            }
            else
            {
                TRY(edge_corner(r - l, b - top, box->corner[c], c, shift[k], &arc, point, &whole,
                                halves));
                TRY(run_line(&run, point[0], point[1]));
                if (arc)
                {
                    TRY(run_curve(&run, alike[k] ? &whole : &halves[0]));
                }
            }
            if (!alike[k])
            {
                break;
            }
        }
        TRY(stream_add(t, &run));
    }
    return LITRYN_OK;
}

/* A gradient (LANGUAGE_12 §5) exact as the graph resolved it, spanning the record's box. */
static void record_gradient(const litryn_gradient *g, litryn_text_svg_gradient *gr)
{
    if (!g->count || g->count > LITRYN_TEXT_SVG_GRADIENT_STOPS)
    {
        return;
    }
    gr->count = (unsigned)g->count;
    gr->radial = g->radial;
    gr->angle_negative = g->angle.negative;
    gr->angle_numerator = g->angle.numerator;
    gr->angle_denominator = g->angle.denominator;
    for (size_t k = 0; k < g->count; ++k)
    {
        const litryn_u32 rgb = g->rgb[k];
        gr->rgb[k][0] = rgb >> 16 & 0xffu;
        gr->rgb[k][1] = rgb >> 8 & 0xffu;
        gr->rgb[k][2] = rgb & 0xffu;
        gr->ink[k] = g->ink[k];
        gr->at_numerator[k] = g->at[k].numerator;
        gr->at_denominator[k] = g->at[k].denominator;
    }
}

/* A stroke's gradient (LANGUAGE_12 §5), exact as the graph resolved it, spanning the box its line
 * paints (litryn_text_svg_stroke_span). */
static void stroke_gradient(const litryn_gradient *g, litryn_text_svg_graphic *stroke)
{
    stroke->gradient = (litryn_text_svg_gradient){0};
    record_gradient(g, &stroke->gradient);
    litryn_text_svg_stroke_span(stroke);
}

/* A shape's fill: its colour, or a gradient exact as the graph resolved it. */
static void fill_paint(const litryn_publishing_graphic *g, litryn_text_svg_graphic *paint)
{
    memcpy(paint->rgb, g->rgb, sizeof(paint->rgb));
    paint->ink = g->ink;
    /* A line's paint is its stroke. */
    paint->overprint =
        (g->overprint & (g->kind == LITRYN_PUBLISHING_LINE ? LITRYN_PUBLISHING_STROKED
                                                           : LITRYN_PUBLISHING_FILLED)) != 0;
    record_gradient(&g->gradient, &paint->gradient);
}

/* A shape, `edges` its stroke's edges when written by edge (NULL: none, or the graph's row). */
static litryn_result paint_shape(paint_stream *t, const litryn_publishing_graphic *g, size_t source,
                                 const litryn_publishing_stroke_edges *edges)
{
    litryn_text_svg_graphic paint = {.source = source, .page = t->page, .before_line = t->before};
    fill_paint(g, &paint);
    const bool path = g->kind == LITRYN_PUBLISHING_PATH;
    if (g->shape != SIZE_MAX || path)
    {
        /* A path's own segments or a declared shape's outline, both relative to x, y. */
        const litryn_publishing_shape *shape = path ? NULL : &t->model->shapes[g->shape];
        const size_t first = path ? g->segments : shape->segments;
        const size_t count = path ? g->segment_count : shape->segment_count;
        if (!count || !(g->paints & (LITRYN_PUBLISHING_FILLED | LITRYN_PUBLISHING_STROKED)))
        {
            return LITRYN_OK; /* A boolean with an empty result, or no paint, paints nothing. */
        }
        /* Its origin, and its stroke's width, materialized as a box's corner and stroke are. */
        litryn_publishing_graphic_box origin;
        litryn_publishing_graphic placed = *g;
        placed.shape = SIZE_MAX;
        placed.kind = LITRYN_PUBLISHING_RECTANGLE;
        placed.paints = g->paints & LITRYN_PUBLISHING_STROKED;
        placed.segment_count = 0;
        const litryn_quantity_length one = {.absolute = {1, 1, false}, .em = {0, 1, false}};
        placed.lengths[2] = placed.lengths[3] = one;
        TRY(litryn_publishing_graphic_materialize(&placed, &origin));
        litryn_layout_unit extent[4];
        paint.path = t->paths + first;
        paint.path_count = count;
        REQUIRE(litryn_path_bounds(paint.path, paint.path_count, extent));
        paint.left = origin.left;
        paint.top = origin.top;
        paint.right = origin.left + extent[2];
        paint.bottom = origin.top + extent[3];
        const bool filled = g->paints & LITRYN_PUBLISHING_FILLED;
        if (!(g->paints & LITRYN_PUBLISHING_STROKED))
        {
            return filled ? stream_add(t, &paint) : LITRYN_OK;
        }
        /* A path's stroke is one more record of the same outline, open outlines left open. */
        litryn_text_svg_graphic stroke = paint;
        stroke.outlined = true;
        stroke.stroke = origin.stroke;
        memcpy(stroke.rgb, g->stroke_rgb, sizeof(stroke.rgb));
        stroke.ink = g->stroke_ink;
        stroke.overprint = (g->overprint & LITRYN_PUBLISHING_STROKED) != 0;
        TRY(stroke_style(g, &stroke));
        stroke_gradient(&g->stroke_gradient, &stroke);
        TRY(paint_stroke(t, g, &paint, filled, &stroke));
        for (size_t end = 0; end < 2; ++end)
        {
            const unsigned kind = end ? g->line.end : g->line.start;
            int64_t at[2], away[2];
            if (kind && outline_end(paint.path, paint.path_count, end, at, away))
            {
                at[0] += origin.left;
                at[1] += origin.top;
                TRY(paint_head(t, &stroke, kind, at, away));
            }
        }
        return LITRYN_OK;
    }
    litryn_publishing_graphic_box box;
    TRY(litryn_publishing_graphic_materialize(g, &box));
    paint.left = box.left;
    paint.top = box.top;
    paint.right = box.right;
    paint.bottom = box.bottom;
    if (g->kind == LITRYN_PUBLISHING_LINE)
    {
        paint.line = true;
        paint.stroke = box.stroke;
        if (!(g->paints & LITRYN_PUBLISHING_STROKED))
        {
            return LITRYN_OK;
        }
        TRY(stroke_style(g, &paint));
        stroke_gradient(&g->gradient, &paint);
        TRY(stream_add(t, &paint));
        /* Its arrowheads, at its start and its end, pointing away from it. */
        const int64_t start[2] = {box.left, box.top}, end[2] = {box.right, box.bottom};
        const int64_t back[2] = {box.left - box.right, box.top - box.bottom};
        const int64_t on[2] = {box.right - box.left, box.bottom - box.top};
        if (g->line.start)
        {
            TRY(paint_head(t, &paint, g->line.start, start, back));
        }
        return g->line.end ? paint_head(t, &paint, g->line.end, end, on) : LITRYN_OK;
    }
    /* An ellipse is its own outline, inscribed in its box; a rectangle's stroke follows its
     * edges. Both are held relative to the box's corner, which the writer adds back. */
    const bool ellipse = g->kind == LITRYN_PUBLISHING_ELLIPSE;
    if (ellipse)
    {
        TRY(litryn_path_ellipse_segments(0, 0, box.right - box.left, box.bottom - box.top,
                                         paint.outline));
        paint.outline_count = 6;
    }
    /* A rectangle with a rounded corner is its own outline too (LANGUAGE_12 §5); with none it
     * stays the plain rectangle. */
    const bool rounded =
        !ellipse && (box.corner[0] || box.corner[1] || box.corner[2] || box.corner[3]);
    if (rounded)
    {
        TRY(litryn_path_rounded_rectangle_segments(0, 0, box.right - box.left, box.bottom - box.top,
                                                   box.corner, paint.outline,
                                                   &paint.outline_count));
    }
    const bool filled = g->paints & LITRYN_PUBLISHING_FILLED;
    if (g->edges)
    {
        REQUIRE(!ellipse);
        REQUIRE(edges || g->edges <= t->model->box_edge_count);
        return paint_edges(t, g, &paint, filled, &box,
                           edges ? edges : &t->model->box_edges[g->edges - 1]);
    }
    if (!(g->paints & LITRYN_PUBLISHING_STROKED))
    {
        return filled ? stream_add(t, &paint) : LITRYN_OK;
    }
    /* Its stroke, one more record of the same shape. */
    litryn_text_svg_graphic stroke = paint;
    stroke.outlined = true;
    stroke.stroke = box.stroke;
    memcpy(stroke.rgb, g->stroke_rgb, sizeof(stroke.rgb));
    stroke.ink = g->stroke_ink;
    stroke.overprint = (g->overprint & LITRYN_PUBLISHING_STROKED) != 0;
    if (!ellipse && !rounded)
    {
        TRY(litryn_path_rectangle_segments(0, 0, box.right - box.left, box.bottom - box.top,
                                           stroke.outline));
        stroke.outline_count = 5;
    }
    TRY(stroke_style(g, &stroke));
    stroke_gradient(&g->stroke_gradient, &stroke);
    return paint_stroke(t, g, &paint, filled, &stroke);
}

static litryn_result paint_graphic(paint_stream *t, const litryn_publishing_graphic *g,
                                   size_t source)
{
    return paint_shape(t, g, source, NULL);
}

/* A frame's own paint (LANGUAGE_12 §5): its fill and stroke as a rectangle of its box `lengths`
 * (x, y, width, height), with its corners, painted before its text as one more source. */
static litryn_result paint_frame_box(paint_stream *t, size_t paint_box,
                                     const litryn_quantity_length lengths[4])
{
    if (!paint_box)
    {
        return LITRYN_OK;
    }
    REQUIRE(paint_box <= t->model->frame_paint_count);
    litryn_publishing_graphic local = t->model->frame_paints[paint_box - 1];
    if (!(local.paints & (LITRYN_PUBLISHING_FILLED | LITRYN_PUBLISHING_STROKED)))
    {
        return LITRYN_OK; /* Only rounded corners: nothing to paint. */
    }
    memcpy(local.lengths, lengths, 4 * sizeof(*lengths));
    return paint_graphic(t, &local, t->next_source++);
}

/* Exactly `u` Q31.32 inches, as a length in lowest terms. */
static litryn_quantity_length unit_length(litryn_layout_unit u)
{
    litryn_u64 n = u < 0 ? (litryn_u64)0 - (litryn_u64)u : (litryn_u64)u;
    litryn_u64 d = (litryn_u64)LITRYN_LAYOUT_ONE_INCH;
    while (n && !(n & 1u) && d > 1)
    {
        n >>= 1;
        d >>= 1;
    }
    return (litryn_quantity_length){.absolute = {n, n ? d : 1, u < 0}, .em = {0, 1, false}};
}

/* A frame length in layout units: zero, or its magnitude's materialized, signed. */
static litryn_result frame_unit(litryn_quantity_length v, litryn_layout_unit *out)
{
    if (!v.absolute.numerator)
    {
        *out = 0;
        return LITRYN_OK;
    }
    litryn_quantity_length magnitude = v;
    magnitude.absolute.negative = false;
    TRY(litryn_layout_from_length(magnitude, out));
    REQUIRE(*out < (INT64_C(1) << 50));
    *out = v.absolute.negative ? -*out : *out;
    return LITRYN_OK;
}

/* A frame's column rules (LANGUAGE_12 §5): in each gutter between its columns, a line down its
 * middle from the inset box's top to its bottom, in the frame's coordinates, as a \line with the
 * rule's stroke, each a paint source no object owns. Gutter k's middle is the inset box's left plus
 * k column widths and k - 1/2 gutters, the column width (inner width less the gutters, over the
 * columns) taken once in layout units, floored. */
static litryn_result paint_frame_rules(paint_stream *t, const litryn_publishing_frame *f)
{
    if (!f->rule_box || f->columns < 2 || f->shaped || f->along)
    {
        return LITRYN_OK;
    }
    REQUIRE(f->rule_box <= t->model->frame_paint_count && f->columns <= 16);
    litryn_layout_unit v[LITRYN_PUBLISHING_FRAME_LENGTHS];
    for (size_t k = 0; k < LITRYN_PUBLISHING_FRAME_LENGTHS; ++k)
    {
        TRY(frame_unit(f->lengths[k], &v[k]));
    }
    const litryn_layout_unit inset = v[LITRYN_PUBLISHING_INSET],
                             gutter = v[LITRYN_PUBLISHING_GUTTER];
    const litryn_layout_unit left = v[LITRYN_PUBLISHING_X] + inset,
                             top = v[LITRYN_PUBLISHING_Y] + inset;
    const litryn_layout_unit width = v[LITRYN_PUBLISHING_WIDTH] - 2 * inset,
                             height = v[LITRYN_PUBLISHING_HEIGHT] - 2 * inset;
    const litryn_layout_unit columns = (litryn_layout_unit)f->columns;
    const litryn_layout_unit spread = width - (columns - 1) * gutter;
    if (spread <= 0 || height <= 0)
    {
        return LITRYN_OK; /* No room for columns: no gutters to rule. */
    }
    const litryn_layout_unit column = spread / columns;
    for (litryn_layout_unit k = 1; k < columns; ++k)
    {
        litryn_publishing_graphic rule = t->model->frame_paints[f->rule_box - 1];
        rule.lengths[0] = unit_length(left + k * column + (k - 1) * gutter + gutter / 2);
        rule.lengths[1] = unit_length(top);
        rule.lengths[2] = unit_length(0);
        rule.lengths[3] = unit_length(height);
        TRY(paint_graphic(t, &rule, t->next_source++));
    }
    return LITRYN_OK;
}

/* Whether two lines lie in one column: its box, page and frame (not their order). */
static bool same_column(litryn_line_box a, litryn_line_box b)
{
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom &&
           a.page == b.page && a.frame == b.frame;
}

/* One part of a paragraph box (LANGUAGE_12 §6), `rect` its left, top, right and bottom. A box
 * broken across columns, frames or pages is open where it breaks (`open_top`, `open_bottom`): no
 * edge is drawn there and its corners there are square. A part that breaks nowhere is the box
 * painted as a frame's is. */
static litryn_result paint_box_part(paint_stream *t, const litryn_paragraph_box *box,
                                    const litryn_layout_unit rect[4], bool open_top,
                                    bool open_bottom)
{
    if (!(box->paint.paints & (LITRYN_PUBLISHING_FILLED | LITRYN_PUBLISHING_STROKED)) ||
        rect[0] >= rect[2] || rect[1] >= rect[3])
    {
        return LITRYN_OK;
    }
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_publishing_graphic g = box->paint;
    g.lengths[0] = unit_length(rect[0]);
    g.lengths[1] = unit_length(rect[1]);
    g.lengths[2] = unit_length(rect[2] - rect[0]);
    g.lengths[3] = unit_length(rect[3] - rect[1]);
    g.edges = box->edged ? 1 : 0;
    const size_t source = t->next_source++;
    if (!open_top && !open_bottom)
    {
        return paint_shape(t, &g, source, box->edged ? &box->edges : NULL);
    }
    for (size_t k = 0; k < 4; ++k)
    {
        if ((k < 2 && open_top) || (k >= 2 && open_bottom))
        {
            g.corner.radius[k] = zero;
        }
    }
    bool rounded = false;
    for (size_t k = 0; k < 4; ++k)
    {
        rounded |= g.corner.radius[k].absolute.numerator != 0;
    }
    if (box->edged || !rounded || !(g.paints & LITRYN_PUBLISHING_STROKED))
    {
        /* Its edges, the one line a stroke of one line is on each, less those where it breaks,
         * rounded where it closes. */
        litryn_publishing_stroke_edges edges = {0};
        if (box->edged)
        {
            edges = box->edges;
        }
        else if (g.paints & LITRYN_PUBLISHING_STROKED)
        {
            litryn_publishing_stroke_edge one = {.line = g.line};
            one.line.painted = true;
            one.line.rgb =
                (litryn_u32)(g.stroke_rgb[0] << 16 | g.stroke_rgb[1] << 8 | g.stroke_rgb[2]);
            one.line.ink = g.stroke_ink;
            one.line.width = g.lengths[4];
            edges = (litryn_publishing_stroke_edges){.written = 0xf, .edge = {one, one, one, one}};
        }
        edges.written &= (unsigned char)~((open_top ? 1u : 0u) | (open_bottom ? 4u : 0u));
        bool stroked = false;
        for (size_t k = 0; k < 4; ++k)
        {
            stroked |= (edges.written >> k & 1u) && edges.edge[k].line.painted;
        }
        g.paints = (unsigned char)((g.paints & LITRYN_PUBLISHING_FILLED) |
                                   (stroked ? LITRYN_PUBLISHING_STROKED : 0u));
        g.edges = stroked ? 1 : 0;
        return g.paints ? paint_shape(t, &g, source, stroked ? &edges : NULL) : LITRYN_OK;
    }
    /* Rounded and stroked by one line, broken on one side: its fill rounded where it closes, its
     * stroke the outline open where it breaks, aligned against the part it closes. */
    litryn_publishing_graphic_box at;
    TRY(litryn_publishing_graphic_materialize(&g, &at));
    litryn_text_svg_graphic fill = {.source = source,
                                    .page = t->page,
                                    .before_line = t->before,
                                    .left = at.left,
                                    .top = at.top,
                                    .right = at.right,
                                    .bottom = at.bottom};
    fill_paint(&g, &fill);
    TRY(litryn_path_rounded_rectangle_segments(0, 0, at.right - at.left, at.bottom - at.top,
                                               at.corner, fill.outline, &fill.outline_count));
    litryn_text_svg_graphic stroke = fill;
    stroke.outlined = true;
    stroke.stroke = at.stroke;
    memcpy(stroke.rgb, g.stroke_rgb, sizeof(stroke.rgb));
    stroke.ink = g.stroke_ink;
    TRY(litryn_path_rounded_open_segments(0, 0, at.right - at.left, at.bottom - at.top, at.corner,
                                          open_top, stroke.outline, &stroke.outline_count));
    TRY(stroke_style(&g, &stroke));
    stroke_gradient(&g.stroke_gradient, &stroke);
    return paint_stroke(t, &g, &fill, (g.paints & LITRYN_PUBLISHING_FILLED) != 0, &stroke);
}

/* A table's parts (LANGUAGE_12 §8), from record `first` while they belong to display line `line`,
 * each a box painted as a frame's is. */
static litryn_result paint_table_records(paint_stream *t, const litryn_native_presentation *owner,
                                         size_t first, size_t line)
{
    const litryn_native_table_paint *records = owner->table_paints.data;
    for (size_t r = first; r < owner->table_paints.length && records[r].line == line; ++r)
    {
        REQUIRE(records[r].box < owner->boxes.length);
        TRY(paint_box_part(t, &((const litryn_paragraph_box *)owner->boxes.data)[records[r].box],
                           records[r].rect, false, false));
    }
    return LITRYN_OK;
}

/* The paragraph boxes of the lines this layer paints (LANGUAGE_12 §6): the scene's lines from
 * `before` on whose frame is on `page` at `paint`. Each run of paragraphs sharing a box draws one
 * part in every column it has lines in: across the column (`box-width: column`), as far as its
 * lines' text reaches (`text`) or that length from the column's start, from its first line's top
 * to its last line's bottom in that column, widened by its inset where the run starts and ends,
 * within the column. Behind the text, after the frame's own paint. */
static litryn_result paint_paragraph_boxes(paint_stream *t, size_t page, unsigned paint)
{
    if (!t->boxes)
    {
        return LITRYN_OK;
    }
    litryn_native_scene *s = t->s;
    const litryn_native_scene_line *lines = s->lines.data;
    const child *children = s->children.data;
    size_t k = t->before;
    while (k < s->lines.length)
    {
        TRY(charge(s, 1));
        const litryn_native_scene_ref ref = lines[k].owner;
        const child *c = &children[ref.story];
        const litryn_text_display_view *d = &c->display;
        const litryn_publishing_frame *f = &t->model->frames[d->line_frames[ref.local]];
        if (f->page != page || f->paint != paint)
        {
            break;
        }
        const litryn_native_presentation *owner = c->owner;
        const size_t table = owner && ref.local < owner->line_tables.length
                                 ? ((const size_t *)owner->line_tables.data)[ref.local]
                                 : 0;
        if (table)
        {
            /* The tables whose first placed line this is, behind every line. */
            TRY(paint_table_records(t, owner, table - 1, ref.local));
        }
        const size_t run = owner && ref.local < owner->line_runs.length
                               ? ((const size_t *)owner->line_runs.data)[ref.local]
                               : 0;
        if (!run || !d->line_boxes)
        {
            ++k;
            continue;
        }
        REQUIRE(run <= owner->box_runs.length);
        const litryn_native_box_run *r =
            &((const litryn_native_box_run *)owner->box_runs.data)[run - 1];
        REQUIRE(r->box < owner->boxes.length);
        const litryn_paragraph_box *box =
            &((const litryn_paragraph_box *)owner->boxes.data)[r->box];
        /* Lanes paint their box across their column (litryn_text_display_view.line_columns). */
        const litryn_line_box *columns = d->line_columns ? d->line_columns : d->line_boxes;
        const litryn_line_box column = columns[ref.local];
        litryn_layout_unit top = d->lines[ref.local].block_start;
        litryn_layout_unit bottom = d->lines[ref.local].block_end;
        size_t first = d->lines[ref.local].input_line, last = first;
        size_t e = k + 1;
        for (; e < s->lines.length; ++e)
        {
            const litryn_native_scene_ref next = lines[e].owner;
            if (next.story != ref.story || next.local >= owner->line_runs.length ||
                ((const size_t *)owner->line_runs.data)[next.local] != run ||
                !same_column(columns[next.local], column))
            {
                break;
            }
            TRY(charge(s, 1));
            const litryn_glyph_geometry_line *line = &d->lines[next.local];
            top = line->block_start < top ? line->block_start : top;
            bottom = line->block_end > bottom ? line->block_end : bottom;
            first = line->input_line < first ? line->input_line : first;
            last = line->input_line > last ? line->input_line : last;
        }
        const bool open_top = first > r->first, open_bottom = last < r->last;
        litryn_layout_unit inset[4] = {0};
        for (size_t side = 0; side < 4; ++side)
        {
            if (box->inset[side].absolute.numerator)
            {
                TRY(litryn_layout_from_length(box->inset[side], &inset[side]));
            }
        }
        if (!open_top)
        {
            top = top - column.top > inset[0] ? top - inset[0] : column.top;
        }
        if (!open_bottom)
        {
            bottom = column.bottom - bottom > inset[2] ? bottom + inset[2] : column.bottom;
        }
        litryn_layout_unit rect[4] = {column.left, top, column.right, bottom};
        if (box->width_kind == 1 && r->text_left <= r->text_right)
        {
            rect[0] = column.left + r->text_left - inset[3];
            rect[2] = column.left + r->text_right + inset[1];
        }
        else if (box->width_kind == 2)
        {
            litryn_layout_unit width = 0;
            TRY(litryn_layout_from_length(box->width, &width));
            rect[2] = column.left + width;
        }
        TRY(paint_box_part(t, box, rect, open_top, open_bottom));
        k = e;
    }
    return LITRYN_OK;
}

static litryn_result paint_artwork(paint_stream *t, size_t owner, unsigned depth);
static litryn_result paint_artwork_placed(paint_stream *t, size_t owner, unsigned depth,
                                          const litryn_publishing_placement *placement);
static litryn_result paint_artwork_part(paint_stream *t, size_t owner, unsigned depth,
                                        const litryn_publishing_placement *placement,
                                        unsigned part);

static litryn_result effect_refused(paint_stream *t, litryn_authored_origin at,
                                    litryn_publishing_hint hint);
static litryn_authored_origin shade_at(const litryn_publishing_effect *e);

/* A group with a shadow or a glow over something it paints (its bounds are all zero otherwise), or
 * over a frame's text, whose ink paint bounds. */
static bool group_shaded(const litryn_publishing_node *node)
{
    const int64_t *b = node->effect.shade_bounds;
    return litryn_publishing_effect_shaded(&node->effect) &&
           (b[0] || b[1] || b[2] || b[3] || node->effect.shade_text || node->effect.shade_device);
}

/* Open a group's scope, defining its mask first. A neutral group opens nothing. A shaded group
 * (LANGUAGE_12 §5: effects after the transform, before opacity and blend) opens two: an outer one
 * with its opacity and blend, then its shadow's and glow's image records, filled when its content
 * is known (close_group), then the inner one with its transform, clip and fit. */
static litryn_result open_group(paint_stream *t, const litryn_publishing_node *node, unsigned depth)
{
    const litryn_publishing_effect *e = &node->effect;
    const litryn_publishing_view *model = t->model;
    litryn_text_svg_scope scope = {.matrix = e->matrix,
                                   .opacity = e->has_opacity ? e->opacity_fixed : LITRYN_AFFINE_ONE,
                                   .blend = e->blend};
    const bool shaded = group_shaded(node);
    if (shaded && t->shading)
    {
        /* Only an object set in a shaded group's text brings one here (the graph refuses the
         * rest): a nested effect, refused at the outer group's option. */
        return effect_refused(t, shade_at(t->shade_effect), LITRYN_PUBLISHING_HINT_EFFECT_CONTENT);
    }
    if (shaded)
    {
        REQUIRE(e->mask == SIZE_MAX);
        t->shade_effect = e;
        t->shade_device = e->shade_device;
        t->shade_refused = LITRYN_PUBLISHING_HINT_NONE;
        t->shade_map = litryn_affine_identity();
        if (e->shade_device)
        {
            /* Page space: every scope open around the group, outermost first, from those around
             * the place a figure set in text stands in (figure_scopes). A mask's body paints in
             * the coordinates of the scope it masks, whose map stands for its definition. */
            const litryn_text_svg_graphic *records = t->s->graphics.data;
            t->shade_map = t->figure ? t->figure_map : t->shade_map;
            t->shade_refused = t->figure && t->figure_masked ? LITRYN_PUBLISHING_HINT_EFFECT_PLACE
                                                             : t->shade_refused;
            for (unsigned k = 0; k < t->open_count; ++k)
            {
                const litryn_text_svg_graphic *g = &records[t->open[k]];
                const litryn_affine *map =
                    g->op == LITRYN_TEXT_SVG_MASK_OPEN ? &t->mask_maps[k] : &g->scope.matrix;
                litryn_affine product;
                TRY(litryn_affine_multiply(&t->shade_map, map, &product));
                t->shade_map = product;
            }
        }
        const litryn_text_svg_scope outer = {
            .matrix = litryn_affine_identity(), .opacity = scope.opacity, .blend = scope.blend};
        TRY(stream_op(t, LITRYN_TEXT_SVG_OPEN, &outer));
        for (unsigned which = 0; which < LITRYN_PUBLISHING_SHADES; ++which)
        {
            t->shade_images[which] = SIZE_MAX;
            if (e->shade[which].present)
            {
                t->shade_images[which] = t->s->graphics.length;
                const litryn_text_svg_graphic waiting = {
                    .source = t->next_source++, .page = t->page, .before_line = t->before};
                TRY(stream_add(t, &waiting));
            }
        }
        scope.opacity = LITRYN_AFFINE_ONE;
        scope.blend = LITRYN_PUBLISHING_BLEND_NORMAL;
        t->shading = true;
        t->shade_images[LITRYN_PUBLISHING_SHADES] = SIZE_MAX;
        if (e->has_feather)
        {
            /* A feather: the group through a soft mask of its own coverage, defined here and named
             * by a scope of its own in the parent's coordinates. */
            const unsigned feather = ++t->masks;
            const litryn_text_svg_graphic definition = {.op = LITRYN_TEXT_SVG_MASK_OPEN,
                                                        .source = feather - 1,
                                                        .page = t->page,
                                                        .before_line = t->before};
            TRY(stream_add(t, &definition));
            t->mask_maps[t->open_count - 1] = litryn_affine_identity();
            t->shade_images[LITRYN_PUBLISHING_SHADES] = t->s->graphics.length;
            const litryn_text_svg_graphic waiting = {
                .source = t->next_source++, .page = t->page, .before_line = t->before};
            TRY(stream_add(t, &waiting));
            TRY(stream_op(t, LITRYN_TEXT_SVG_MASK_CLOSE, NULL));
            const litryn_text_svg_scope masked = {
                .matrix = litryn_affine_identity(), .opacity = LITRYN_AFFINE_ONE, .mask = feather};
            TRY(stream_op(t, LITRYN_TEXT_SVG_OPEN, &masked));
        }
    }
    if (e->mask != SIZE_MAX)
    {
        scope.mask = ++t->masks;
        /* Its source holds this ordinal until the page's records are in their final order. */
        litryn_text_svg_graphic definition = {.op = LITRYN_TEXT_SVG_MASK_OPEN,
                                              .source = scope.mask - 1,
                                              .page = t->page,
                                              .before_line = t->before};
        TRY(stream_add(t, &definition));
        /* Its body paints in the masked scope's coordinates, which open after it. */
        t->mask_maps[t->open_count - 1] = scope.matrix;
        TRY(paint_artwork(t, e->mask, depth + 1));
        TRY(stream_op(t, LITRYN_TEXT_SVG_MASK_CLOSE, NULL));
    }
    if (e->clip != SIZE_MAX)
    {
        const litryn_publishing_shape *shape = &model->shapes[e->clip];
        scope.clipped = true;
        scope.clip = t->paths + shape->segments;
        scope.clip_count = shape->segment_count;
    }
    t->shade_inner = shaded ? t->s->graphics.length : t->shade_inner;
    TRY(stream_op(t, LITRYN_TEXT_SVG_OPEN, &scope));
    if (e->fit == LITRYN_PUBLISHING_FIT_NONE)
    {
        return LITRYN_OK;
    }
    /* Its children fitted into its box: inside the clip and mask, which are in the box's
     * coordinates (LANGUAGE_12 §5). */
    const litryn_text_svg_scope fit = {.matrix = e->fit_matrix, .opacity = LITRYN_AFFINE_ONE};
    return stream_op(t, LITRYN_TEXT_SVG_OPEN, &fit);
}

/* A stroke as the raster reads it (effect_raster.h): its line, its outline (a line's two ends, made
 * in `boxes`), and an aligned one twice as wide inside a scope clipped to its outline (inside,
 * non-zero) or to the room around it without it (outside, even-odd), as the writers clip it. */
static litryn_result shade_stroke(const litryn_text_svg_graphic *g, litryn_affine map,
                                  litryn_vector *items, litryn_vector *boxes)
{
    REQUIRE(g->dash_count <= LITRYN_EFFECT_DASHES);
    litryn_effect_item it = {.op = LITRYN_EFFECT_STROKE,
                             .matrix = map,
                             .width = g->align ? 2 * g->stroke : g->stroke,
                             .miter = g->miter ? g->miter : INT64_C(4) << 32,
                             .cap = g->cap,
                             .join = g->join,
                             .dash_count = g->dash_count};
    memcpy(it.dash, g->dash, g->dash_count * sizeof(g->dash[0]));
    if (g->line)
    {
        const litryn_path_segment ends[2] = {
            {.verb = LITRYN_PATH_MOVE, .x = {g->left}, .y = {g->top}},
            {.verb = LITRYN_PATH_LINE, .x = {g->right}, .y = {g->bottom}}};
        TRY(litryn_vector_append(boxes, ends, 2)); /* Within its reservation. */
        it.path = (const litryn_path_segment *)boxes->data + boxes->length - 2;
        it.count = 2;
        return litryn_vector_append(items, &it, 1);
    }
    it.path = g->path ? g->path : g->outline;
    it.count = g->path ? g->path_count : g->outline_count;
    it.dx = g->left;
    it.dy = g->top;
    if (!g->align)
    {
        return litryn_vector_append(items, &it, 1);
    }
    litryn_effect_item clip = {.op = LITRYN_EFFECT_OPEN,
                               .matrix = map,
                               .path = it.path,
                               .count = it.count,
                               .dx = g->left,
                               .dy = g->top,
                               .clipped = true,
                               .opacity = LITRYN_AFFINE_ONE};
    if (g->align == 2)
    {
        /* The room the writers clip to: the extent widened by four widths, around the outline,
         * all relative to the outline's corner. */
        const int64_t room = 4 * g->stroke;
        litryn_path_segment around[5];
        TRY(litryn_path_rectangle_segments(-room, -room, g->right - g->left + room,
                                           g->bottom - g->top + room, around));
        TRY(litryn_vector_append(boxes, around, 5));
        TRY(litryn_vector_append(boxes, it.path, it.count));
        clip.path = (const litryn_path_segment *)boxes->data + boxes->length - 5 - it.count;
        clip.count = 5 + it.count;
        clip.even_odd = true;
    }
    const litryn_effect_item close = {.op = LITRYN_EFFECT_CLOSE};
    TRY(litryn_vector_append(items, &clip, 1));
    TRY(litryn_vector_append(items, &it, 1));
    return litryn_vector_append(items, &close, 1);
}

/* Paint refused an effect where only paint can see why: the problem at its option. */
static litryn_result effect_refused(paint_stream *t, litryn_authored_origin at,
                                    litryn_publishing_hint hint)
{
    if (t->s->refusal)
    {
        *t->s->refusal = (litryn_native_scene_refusal){.hint = hint, .origin = at};
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Where a shaded group's refusals stand, as the graph's: its shadow, else its glow, else its
 * feather. */
static litryn_authored_origin shade_at(const litryn_publishing_effect *e)
{
    return e->shade[LITRYN_PUBLISHING_SHADOW].present ? e->shade[LITRYN_PUBLISHING_SHADOW].binding
           : e->shade[LITRYN_PUBLISHING_GLOW].present ? e->shade[LITRYN_PUBLISHING_GLOW].binding
                                                      : e->feather_binding;
}

/* A shaded group's text as the raster reads it: each glyph's outline once per story, face and
 * glyph (`glyphs`, which items point into once it is full), the faces of each story opened when
 * first read. */
typedef struct glyph_entry
{
    size_t story, first, count;
    litryn_u64 face;
    litryn_u32 glyph;
    bool used;
} glyph_entry;

typedef struct shade_text
{
    size_t from, to;      /* The group's frames' lines, [from, to). */
    litryn_vector glyphs; /* litryn_path_segment */
    glyph_entry *table;
    size_t slots;
    litryn_text_svg_outlines **readers; /* One per child, or NULL. */
    size_t reader_count;
} shade_text;

static void shade_text_release(litryn_native_scene *s, shade_text *x)
{
    for (size_t i = 0; x->readers && i < x->reader_count; ++i)
    {
        litryn_text_svg_outlines_close(x->readers[i]);
    }
    if (x->readers)
    {
        litryn_deallocate(s->allocator, x->readers, x->reader_count * sizeof(*x->readers),
                          _Alignof(litryn_text_svg_outlines *));
    }
    if (x->table)
    {
        litryn_deallocate(s->allocator, x->table, x->slots * sizeof(*x->table),
                          _Alignof(glyph_entry));
    }
    litryn_vector_destroy(&x->glyphs);
    *x = (shade_text){0};
}

/* The display line a scene line is, and its page's records. */
static const litryn_glyph_geometry_line *scene_line(const litryn_native_scene *s, size_t line,
                                                    const litryn_text_display_view **display)
{
    const litryn_native_scene_ref ref =
        ((const litryn_native_scene_line *)s->lines.data)[line].owner;
    *display = &((const child *)s->children.data)[ref.story].display;
    return &(*display)->lines[ref.local];
}

/* Its glyph's outline, read once (litryn_text_svg_glyph_outline). */
static litryn_result glyph_find(shade_text *x, size_t story, litryn_u64 face, litryn_u32 glyph,
                                glyph_entry **out)
{
    size_t at = (size_t)(((story * UINT64_C(0x9e3779b97f4a7c15)) ^ (face << 32) ^ glyph) *
                         UINT64_C(11400714819323198485)) &
                (x->slots - 1);
    while (x->table[at].used && (x->table[at].story != story || x->table[at].face != face ||
                                 x->table[at].glyph != glyph))
    {
        at = (at + 1) & (x->slots - 1);
    }
    glyph_entry *e = &x->table[at];
    if (!e->used)
    {
        *e = (glyph_entry){
            .story = story, .first = x->glyphs.length, .face = face, .glyph = glyph, .used = true};
        TRY(litryn_text_svg_glyph_outline(x->readers[story], face, glyph, &x->glyphs));
        e->count = x->glyphs.length - e->first;
    }
    *out = e;
    return LITRYN_OK;
}

/* Lines [from, to) as the raster will read them: every outline read and every rule's box counted
 * (`rules`). Their figures and objects are records of the group's by now (shade_figures). */
static litryn_result text_prepare(paint_stream *t, shade_text *x, size_t from, size_t to,
                                  size_t *rules, bool *stroked)
{
    litryn_native_scene *s = t->s;
    const litryn_native_scene_line *lines = s->lines.data;
    size_t draws = 0;
    for (size_t l = from; l < to; ++l)
    {
        const litryn_text_display_view *d;
        draws += scene_line(s, l, &d)->glyph_count;
    }
    TRY(charge(s, draws));
    x->slots = 2;
    while (x->slots < 2 * draws)
    {
        REQUIRE(x->slots <= SIZE_MAX / 4 / sizeof(glyph_entry));
        x->slots *= 2;
    }
    TRY(litryn_allocate(s->allocator, x->slots * sizeof(*x->table), _Alignof(glyph_entry),
                        (void **)&x->table));
    memset(x->table, 0, x->slots * sizeof(*x->table));
    x->reader_count = s->children.length;
    TRY(litryn_allocate(s->allocator, x->reader_count * sizeof(*x->readers),
                        _Alignof(litryn_text_svg_outlines *), (void **)&x->readers));
    memset(x->readers, 0, x->reader_count * sizeof(*x->readers));
    *rules = 0;
    for (size_t l = from; l < to; ++l)
    {
        const litryn_text_display_view *d;
        const litryn_glyph_geometry_line *gl = scene_line(s, l, &d);
        const litryn_text_display_page_records *r = &d->page_records[gl->page];
        const size_t story = lines[l].owner.story;
        if (!x->readers[story])
        {
            TRY(litryn_text_svg_outlines_open(s->allocator, d, &x->readers[story]));
        }
        for (size_t k = gl->first_glyph; k < gl->first_glyph + gl->glyph_count; ++k)
        {
            const litryn_text_draw draw = litryn_text_display_page_draw(r, k - r->first_draw);
            const litryn_text_draw_style *style = &r->styles[draw.style - r->first_style];
            glyph_entry *entry;
            if (style->materialized_size)
            {
                TRY(glyph_find(x, lines[l].owner.story, draw.geometry.face.value,
                               draw.geometry.glyph, &entry));
            }
            *stroked = *stroked || style->stroke_width;
        }
        for (size_t k = 0; k < d->rule_count; ++k)
        {
            *rules += d->rules[k].page == gl->page && d->rules[k].line == lines[l].owner.local;
        }
    }
    return LITRYN_OK;
}

/* Line l's glyphs, each its outline through the map that sets it, then its rules' boxes, at `map`.
 */
static litryn_result text_items(paint_stream *t, shade_text *x, size_t l, const litryn_affine *map,
                                litryn_vector *items, litryn_vector *boxes)
{
    litryn_native_scene *s = t->s;
    const litryn_native_scene_line *lines = s->lines.data;
    const litryn_text_display_view *d;
    const litryn_glyph_geometry_line *gl = scene_line(s, l, &d);
    const litryn_text_display_page_records *r = &d->page_records[gl->page];
    for (size_t k = gl->first_glyph; k < gl->first_glyph + gl->glyph_count; ++k)
    {
        TRY(charge(s, 1));
        const litryn_text_draw draw = litryn_text_display_page_draw(r, k - r->first_draw);
        const litryn_text_draw_style *style = &r->styles[draw.style - r->first_style];
        if (!style->materialized_size)
        {
            continue;
        }
        glyph_entry *entry;
        TRY(glyph_find(x, lines[l].owner.story, draw.geometry.face.value, draw.geometry.glyph,
                       &entry));
        if (!entry->count)
        {
            continue; /* An empty glyph: a space. */
        }
        const litryn_glyph_geometry_glyph *g = &draw.geometry;
        litryn_affine set;
        TRY(litryn_effect_glyph_map(style->materialized_size, style->units_per_em,
                                    g->horizontal_scale_numerator, g->horizontal_scale_denominator,
                                    litryn_text_draw_style_turned(style) ? style->axes : NULL,
                                    g->inline_origin, g->block_origin, &set));
        litryn_effect_item it = {.op = LITRYN_EFFECT_FILL,
                                 .path = (const litryn_path_segment *)x->glyphs.data + entry->first,
                                 .count = entry->count};
        TRY(litryn_affine_multiply(map, &set, &it.matrix));
        TRY(litryn_vector_append(items, &it, 1));
    }
    for (size_t k = 0; k < d->rule_count; ++k)
    {
        if (d->rules[k].page != gl->page || d->rules[k].line != lines[l].owner.local)
        {
            continue;
        }
        int64_t box[4];
        TRY(litryn_text_svg_rule_box(x->readers[lines[l].owner.story], &d->rules[k], box));
        litryn_path_segment rect[5];
        TRY(litryn_path_rectangle_segments(box[0], box[1], box[2], box[3], rect));
        TRY(litryn_vector_append(boxes, rect, 5)); /* Within its reservation: it never moves. */
        const litryn_effect_item it = {.op = LITRYN_EFFECT_FILL,
                                       .matrix = *map,
                                       .path = (const litryn_path_segment *)boxes->data +
                                               boxes->length - 5,
                                       .count = 5};
        TRY(litryn_vector_append(items, &it, 1));
    }
    return LITRYN_OK;
}

/* A hard shade's copy of the group's text: what text_items gives the raster, each glyph's outline
 * through the map that sets it and each rule's box, as one filled record (non-zero) in its line's
 * coordinates, `before_line` holding that line until shade_vector places it after every record
 * that precedes the line. No glyph or font is written again: the copy is the shape the text
 * covers, exactly what the raster covers before its blur, and no reader finds its text twice. The
 * segments are kept for the scene's life (litryn_native_scene.outlines), relative to each record's
 * corner as a path record holds them. */
static litryn_result text_copies(paint_stream *t, shade_text *x, litryn_vector *out)
{
    static const size_t points[] = {1, 1, 2, 3, 0};
    litryn_native_scene *s = t->s;
    const litryn_native_scene_line *lines = s->lines.data;
    const litryn_affine identity = litryn_affine_identity();
    size_t rules = 0;
    for (size_t l = x->from; l < x->to; ++l)
    {
        const litryn_text_display_view *d;
        const litryn_glyph_geometry_line *gl = scene_line(s, l, &d);
        for (size_t k = 0; k < d->rule_count; ++k)
        {
            rules += d->rules[k].page == gl->page && d->rules[k].line == lines[l].owner.local;
        }
    }
    REQUIRE(rules <= SIZE_MAX / 5);
    litryn_vector items, boxes, starts, kept = {0};
    TRY(litryn_vector_init(&items, s->allocator, sizeof(litryn_effect_item),
                           _Alignof(litryn_effect_item)));
    litryn_result r = litryn_vector_init(&boxes, s->allocator, sizeof(litryn_path_segment),
                                         _Alignof(litryn_path_segment));
    r = r == LITRYN_OK ? litryn_vector_init(&starts, s->allocator, sizeof(size_t), _Alignof(size_t))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_init(&kept, s->allocator, sizeof(litryn_path_segment),
                                            _Alignof(litryn_path_segment))
                       : r;
    /* Reserved once: rules' items point into it. */
    r = r == LITRYN_OK ? litryn_vector_reserve_exact(&boxes, 5 * rules) : r;
    for (size_t l = x->from; r == LITRYN_OK && l < x->to; ++l)
    {
        r = litryn_vector_append(&starts, &items.length, 1);
        r = r == LITRYN_OK ? text_items(t, x, l, &identity, &items, &boxes) : r;
    }
    r = r == LITRYN_OK ? litryn_vector_append(&starts, &items.length, 1) : r;
    const litryn_effect_item *all = items.data;
    size_t segments = 0;
    for (size_t i = 0; r == LITRYN_OK && i < items.length; ++i)
    {
        r = all[i].count <= SIZE_MAX - segments ? LITRYN_OK : LITRYN_ERROR_LIMIT;
        segments += r == LITRYN_OK ? all[i].count : 0;
    }
    r = r == LITRYN_OK ? litryn_vector_reserve_exact(&kept, segments) : r;
    r = r == LITRYN_OK ? litryn_vector_reserve(out, items.length) : r;
    r = r == LITRYN_OK ? litryn_vector_reserve(&s->outlines, s->outlines.length + 1) : r;
    const size_t *start = starts.data;
    for (size_t l = x->from; r == LITRYN_OK && l < x->to; ++l)
    {
        for (size_t i = start[l - x->from]; r == LITRYN_OK && i < start[l - x->from + 1]; ++i)
        {
            const litryn_effect_item *it = &all[i];
            REQUIRE(it->op == LITRYN_EFFECT_FILL && !it->dx && !it->dy);
            const size_t first = kept.length;
            int64_t box[4] = {INT64_MAX, INT64_MAX, INT64_MIN, INT64_MIN};
            for (size_t k = 0; r == LITRYN_OK && k < it->count; ++k)
            {
                litryn_path_segment seg = {.verb = it->path[k].verb};
                REQUIRE((unsigned)seg.verb <= LITRYN_PATH_CLOSE);
                for (size_t q = 0; r == LITRYN_OK && q < points[seg.verb]; ++q)
                {
                    r = litryn_affine_apply(&it->matrix, it->path[k].x[q], it->path[k].y[q],
                                            &seg.x[q], &seg.y[q]);
                    r = r == LITRYN_OK && seg.x[q] > -(INT64_C(1) << 60) &&
                                seg.x[q] < (INT64_C(1) << 60) && seg.y[q] > -(INT64_C(1) << 60) &&
                                seg.y[q] < (INT64_C(1) << 60)
                            ? r
                            : LITRYN_ERROR_LIMIT;
                    box[0] = seg.x[q] < box[0] ? seg.x[q] : box[0];
                    box[1] = seg.y[q] < box[1] ? seg.y[q] : box[1];
                    box[2] = seg.x[q] > box[2] ? seg.x[q] : box[2];
                    box[3] = seg.y[q] > box[3] ? seg.y[q] : box[3];
                }
                r = r == LITRYN_OK ? litryn_vector_append(&kept, &seg, 1) : r; /* Reserved. */
            }
            if (r != LITRYN_OK || box[0] > box[2])
            {
                continue; /* Nothing but a close: nothing to fill. */
            }
            litryn_path_segment *held = (litryn_path_segment *)kept.data + first;
            for (size_t k = 0; k < it->count; ++k)
            {
                for (size_t q = 0; q < points[held[k].verb]; ++q)
                {
                    held[k].x[q] -= box[0];
                    held[k].y[q] -= box[1];
                }
            }
            const litryn_text_svg_graphic copy = {.op = LITRYN_TEXT_SVG_PAINT,
                                                  .page = t->page,
                                                  .before_line = l,
                                                  .left = box[0],
                                                  .top = box[1],
                                                  .right = box[2],
                                                  .bottom = box[3],
                                                  .path = held,
                                                  .path_count = it->count};
            r = litryn_vector_append(out, &copy, 1); /* Reserved. */
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&s->outlines, &kept, 1); /* Reserved: it owns the segments now. */
        kept = (litryn_vector){0};
    }
    litryn_vector_destroy(&kept);
    litryn_vector_destroy(&starts);
    litryn_vector_destroy(&boxes);
    litryn_vector_destroy(&items);
    return r;
}

/* A shaded group's content as the raster reads it: its records from its inner scope on, each scope
 * mapped into the group's parent's coordinates, each filled shape and image as an outline, each
 * stroke as a stroke (shade_stroke), and the text of its frames' lines where the writers paint it,
 * after every record that precedes the line (each glyph's outline, each rule's box: text_items).
 * The graph admitted only these (shade_rows in publishing.c); a stroke whose map skews its pen is
 * the raster's to map (litryn_effect_coverage). What only a figure or an object in the text can
 * bring (shade_figures) is vetted here as the graph vets the rest: a mask, a placed PDF page or
 * SVG, and under a hard shade a PNG that can be transparent, refused at the option. */
static litryn_result shade_items(paint_stream *t, const litryn_publishing_effect *e, shade_text *x,
                                 litryn_vector *items, litryn_vector *boxes)
{
    litryn_native_scene *s = t->s;
    const litryn_text_svg_graphic *records = s->graphics.data;
    const size_t end = s->graphics.length;
    size_t room = 0; /* Segments made here: rectangles, lines, an outside stroke's clip. */
    for (size_t i = t->shade_inner; i < end; ++i)
    {
        const litryn_text_svg_graphic *g = &records[i];
        if (g->op != LITRYN_TEXT_SVG_PAINT)
        {
            continue;
        }
        const size_t own = g->path ? g->path_count : g->outline_count;
        room += g->line ? 2 : !own ? 5 : 0;
        room += g->outlined && g->align == 2 ? 5 + own : 0;
    }
    /* The lines between the inner scope's records are the group's frames'. */
    size_t line = records[t->shade_inner].before_line;
    const size_t last = records[end - 1].before_line;
    REQUIRE(line <= last && last <= s->lines.length);
    x->from = line;
    x->to = last;
    if (line < last)
    {
        size_t rules = 0;
        bool stroked = false;
        TRY(text_prepare(t, x, line, last, &rules, &stroked));
        if (stroked)
        {
            /* A text-stroke is no outline the raster or a hard copy takes yet. */
            return effect_refused(t, shade_at(e), LITRYN_PUBLISHING_HINT_EFFECT_CONTENT);
        }
        REQUIRE(rules <= (SIZE_MAX - room) / 5);
        room += 5 * rules;
    }
    /* Reserved once: items point into it. */
    TRY(litryn_vector_reserve_exact(boxes, room));
    const bool hard =
        (e->shade[LITRYN_PUBLISHING_SHADOW].present && e->shade[LITRYN_PUBLISHING_SHADOW].hard) ||
        (e->shade[LITRYN_PUBLISHING_GLOW].present && e->shade[LITRYN_PUBLISHING_GLOW].hard);
    litryn_affine maps[4 * LITRYN_PUBLISHING_GROUP_DEPTH + 8];
    size_t depth = 0;
    maps[0] = t->shade_device ? t->shade_map : litryn_affine_identity();
    for (size_t i = t->shade_inner; i < end; ++i)
    {
        TRY(charge(s, 1));
        const litryn_text_svg_graphic *g = &records[i];
        for (; line < g->before_line; ++line)
        {
            TRY(text_items(t, x, line, &maps[depth], items, boxes));
        }
        litryn_effect_item it = {.op = LITRYN_EFFECT_FILL, .matrix = maps[depth]};
        if (g->op == LITRYN_TEXT_SVG_MASK_OPEN || g->op == LITRYN_TEXT_SVG_MASK_CLOSE ||
            (g->op == LITRYN_TEXT_SVG_OPEN && g->scope.mask) ||
            (g->op == LITRYN_TEXT_SVG_PAINT && g->image.encoded &&
             g->image.format != LITRYN_TEXT_SVG_PNG && g->image.format != LITRYN_TEXT_SVG_JPEG &&
             g->image.format != LITRYN_TEXT_SVG_TIFF))
        {
            /* A mask, a placed PDF page or SVG: only an object in the text brings them here. */
            return effect_refused(t, shade_at(e), LITRYN_PUBLISHING_HINT_EFFECT_CONTENT);
        }
        if (g->op == LITRYN_TEXT_SVG_OPEN)
        {
            REQUIRE(depth + 1 < sizeof(maps) / sizeof(maps[0]));
            TRY(litryn_affine_multiply(&maps[depth], &g->scope.matrix, &maps[depth + 1]));
            ++depth;
            it = (litryn_effect_item){.op = LITRYN_EFFECT_OPEN,
                                      .matrix = maps[depth],
                                      .path = g->scope.clip,
                                      .count = g->scope.clip_count,
                                      .clipped = g->scope.clipped,
                                      .even_odd = g->scope.clip_even_odd,
                                      .opacity = g->scope.opacity};
            TRY(litryn_vector_append(items, &it, 1));
            continue;
        }
        if (g->op == LITRYN_TEXT_SVG_CLOSE)
        {
            REQUIRE(depth);
            --depth;
            it = (litryn_effect_item){.op = LITRYN_EFFECT_CLOSE};
            TRY(litryn_vector_append(items, &it, 1));
            continue;
        }
        REQUIRE(g->op == LITRYN_TEXT_SVG_PAINT);
        if (g->outlined || g->line)
        {
            TRY(shade_stroke(g, maps[depth], items, boxes));
            continue;
        }
        if (g->path || g->outline_count)
        {
            /* An outline held relative to the record's corner. */
            it.path = g->path ? g->path : g->outline;
            it.count = g->path ? g->path_count : g->outline_count;
            it.dx = g->left;
            it.dy = g->top;
            it.even_odd = g->even_odd;
            TRY(litryn_vector_append(items, &it, 1));
            continue;
        }
        int64_t r[4] = {g->left, g->top, g->right, g->bottom};
        litryn_png_header header = {0};
        if ((g->image.encoded && g->image.format == LITRYN_TEXT_SVG_PNG &&
             litryn_png_header_read(g->image.encoded, g->image.bytes, &header) == LITRYN_OK &&
             header.transparent) ||
            (g->image.encoded && g->image.format == LITRYN_TEXT_SVG_TIFF && !g->image.opaque))
        {
            if (hard)
            {
                /* An alpha is no outline to copy: only an object in the text brings one here. */
                return effect_refused(t, shade_at(e), LITRYN_PUBLISHING_HINT_EFFECT_CONTENT);
            }
            /* A PNG that can be transparent, or a TIFF that is: its alpha, the samples the PDF's
             * soft mask holds, decoded for the effect and kept with its file (I2). */
            const unsigned char *rgba = g->image.rgba;
#if LITRYN_NATIVE_RASTER
            if (!rgba)
            {
                litryn_raster_image *owner = NULL;
                litryn_raster_view resource;
                TRY(bank_image(t, g->image.digest, &owner, &resource));
                TRY(litryn_raster_image_pixels(owner, &rgba));
                litryn_raster_image_pixels_release(owner, true); /* Kept: stays valid. */
            }
#endif
            REQUIRE(rgba && g->image.pixel_bytes == (size_t)g->image.width * g->image.height * 4);
            it.op = LITRYN_EFFECT_IMAGE;
            it.pixels = rgba;
            it.pixel_width = g->image.width;
            it.pixel_height = g->image.height;
            it.orientation = g->image.colour.orientation;
            it.digest = g->image.digest;
            memcpy(it.place, g->image.image, sizeof(it.place));
        }
        if (g->image.encoded)
        {
            /* An opaque image covers what shows of it: its window over its rectangle. */
            const litryn_text_svg_image *im = &g->image;
            REQUIRE(im->format == LITRYN_TEXT_SVG_PNG || im->format == LITRYN_TEXT_SVG_JPEG ||
                    im->format == LITRYN_TEXT_SVG_TIFF);
            for (size_t k = 0; k < 2; ++k)
            {
                r[k] = im->clip[k] > im->image[k] ? im->clip[k] : im->image[k];
                r[k + 2] = im->clip[k + 2] < im->image[k + 2] ? im->clip[k + 2] : im->image[k + 2];
            }
        }
        if (r[0] >= r[2] || r[1] >= r[3])
        {
            continue;
        }
        litryn_path_segment box[5];
        TRY(litryn_path_rectangle_segments(r[0], r[1], r[2], r[3], box));
        TRY(litryn_vector_append(boxes, box, 5)); /* Within its reservation: it never moves. */
        it.path = (const litryn_path_segment *)boxes->data + boxes->length - 5;
        it.count = 5;
        TRY(litryn_vector_append(items, &it, 1));
    }
    REQUIRE(!depth);
    return LITRYN_OK;
}

/* An effect's pixels, shared by the scenes that paint them and the cache that keeps them, released
 * by the last on the allocator that made them. */
typedef struct effect_block
{
    size_t references;
    litryn_allocator allocator;
    litryn_effect_pixels pixels;
    unsigned char digest[32]; /* The PNG's SHA-256, computed once. */
} effect_block;

static void block_release(effect_block *b)
{
    if (b && !--b->references)
    {
        const litryn_allocator a = b->allocator;
        litryn_effect_pixels_release(a, &b->pixels);
        litryn_deallocate(a, b, sizeof(*b), _Alignof(effect_block));
    }
}

typedef struct effect_entry
{
    unsigned char *key;
    size_t key_length, generation;
    effect_block *block;
} effect_entry;

struct litryn_effect_cache
{
    litryn_allocator allocator;
    litryn_vector entries; /* effect_entry */
    size_t limit, bytes, generation, hits, misses;
};

litryn_result litryn_effect_cache_create(litryn_allocator a, size_t limit,
                                         litryn_effect_cache **out)
{
    REQUIRE(litryn_allocator_is_valid(a) && out);
    litryn_effect_cache *c = NULL;
    TRY(litryn_allocate(a, sizeof(*c), _Alignof(litryn_effect_cache), (void **)&c));
    *c = (litryn_effect_cache){.allocator = a, .limit = limit};
    const litryn_result r =
        litryn_vector_init(&c->entries, a, sizeof(effect_entry), _Alignof(effect_entry));
    if (r != LITRYN_OK)
    {
        litryn_deallocate(a, c, sizeof(*c), _Alignof(litryn_effect_cache));
        return r;
    }
    *out = c;
    return LITRYN_OK;
}

static void entry_drop(litryn_effect_cache *c, effect_entry *e)
{
    c->bytes -= e->block->pixels.rgba_bytes + e->block->pixels.png_bytes;
    block_release(e->block);
    litryn_deallocate(c->allocator, e->key, e->key_length, 1);
}

void litryn_effect_cache_destroy(litryn_effect_cache *c)
{
    if (!c)
    {
        return;
    }
    effect_entry *entries = c->entries.data;
    for (size_t i = 0; i < c->entries.length; ++i)
    {
        entry_drop(c, &entries[i]);
    }
    litryn_vector_destroy(&c->entries);
    litryn_deallocate(c->allocator, c, sizeof(*c), _Alignof(litryn_effect_cache));
}

void litryn_effect_cache_counts(const litryn_effect_cache *c, size_t *hits, size_t *misses,
                                size_t *entries)
{
    *hits = c ? c->hits : 0;
    *misses = c ? c->misses : 0;
    *entries = c ? c->entries.length : 0;
}

/* A scene's build begins: what it uses from here is this generation's. */
static void cache_begin(litryn_effect_cache *c)
{
    if (c)
    {
        ++c->generation;
    }
}

/* A scene's build ended well: entries it did not use go. */
static void cache_sweep(litryn_effect_cache *c)
{
    if (!c)
    {
        return;
    }
    effect_entry *entries = c->entries.data;
    size_t kept = 0;
    for (size_t i = 0; i < c->entries.length; ++i)
    {
        if (entries[i].generation == c->generation)
        {
            entries[kept++] = entries[i];
        }
        else
        {
            entry_drop(c, &entries[i]);
        }
    }
    c->entries.length = kept;
}

static litryn_result key_words(litryn_vector *key, const int64_t *words, size_t count)
{
    return litryn_vector_append(key, words, count * sizeof(*words));
}

/* Everything an effect's pixels are made of, as exact bytes: each item's operation, map, offset,
 * rule, clip, opacity and outline, then the grid, the paint and the opacity. */
static litryn_result effect_key(litryn_vector *key, const litryn_effect_item *items, size_t count,
                                const litryn_effect_grid *g, const unsigned rgb[3], int64_t opacity)
{
    static const size_t points[] = {1, 1, 2, 3, 0};
    litryn_vector_clear(key);
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_effect_item *it = &items[i];
        const int64_t head[] = {it->op,
                                it->matrix.a,
                                it->matrix.b,
                                it->matrix.c,
                                it->matrix.d,
                                it->matrix.e,
                                it->matrix.f,
                                it->dx,
                                it->dy,
                                it->even_odd,
                                it->clipped,
                                it->opacity,
                                (int64_t)it->count,
                                it->width,
                                it->miter,
                                it->cap,
                                it->join,
                                (int64_t)it->dash_count};
        TRY(key_words(key, head, sizeof(head) / sizeof(head[0])));
        TRY(key_words(key, it->dash, it->dash_count));
        if (it->op == LITRYN_EFFECT_IMAGE)
        {
            /* An image by its file, its size and its place. */
            const int64_t image[] = {it->pixel_width, it->pixel_height, it->place[0],
                                     it->place[1],    it->place[2],     it->place[3]};
            TRY(key_words(key, image, sizeof(image) / sizeof(image[0])));
            TRY(litryn_vector_append(key, it->digest, 32));
        }
        for (size_t k = 0; k < it->count; ++k)
        {
            const litryn_path_segment *seg = &it->path[k];
            int64_t at[7] = {seg->verb};
            for (size_t p = 0; p < points[seg->verb]; ++p)
            {
                at[1 + 2 * p] = seg->x[p];
                at[2 + 2 * p] = seg->y[p];
            }
            TRY(key_words(key, at, 7));
        }
    }
    const int64_t tail[] = {g->origin[0], g->origin[1], g->step, g->box, g->width,
                            g->height,    rgb[0],       rgb[1],  rgb[2], opacity};
    return key_words(key, tail, sizeof(tail) / sizeof(tail[0]));
}

/* An effect's pixels: kept ones whose key is this one's, or computed (and kept when there is room
 * and a cache). `verify` computes them cold all the same and refuses a difference. */
static litryn_result effect_render(litryn_allocator a, const litryn_vector *items,
                                   const litryn_effect_grid *grid, const unsigned rgb[3],
                                   int64_t opacity, bool feather, litryn_effect_pixels *out)
{
    return feather ? litryn_effect_render_feather(a, items->data, items->length, grid, out)
                   : litryn_effect_render(a, items->data, items->length, grid, rgb, opacity, out);
}

static litryn_result effect_pixels(litryn_native_scene *s, const litryn_vector *items,
                                   const litryn_effect_grid *grid, const unsigned rgb[3],
                                   int64_t opacity, bool feather, litryn_vector *key,
                                   effect_block **out)
{
    litryn_effect_cache *c = s->effect_cache;
    if (c)
    {
        TRY(effect_key(key, items->data, items->length, grid, rgb, opacity));
        const int64_t kind = feather;
        TRY(key_words(key, &kind, 1));
        effect_entry *entries = c->entries.data;
        for (size_t i = 0; i < c->entries.length; ++i)
        {
            if (entries[i].key_length != key->length ||
                memcmp(entries[i].key, key->data, key->length))
            {
                continue;
            }
            if (s->effect_verify)
            {
                litryn_effect_pixels cold = {0};
                TRY(effect_render(s->allocator, items, grid, rgb, opacity, feather, &cold));
                const litryn_effect_pixels *kept = &entries[i].block->pixels;
                const bool same = cold.png_bytes == kept->png_bytes &&
                                  cold.rgba_bytes == kept->rgba_bytes &&
                                  !memcmp(cold.png, kept->png, cold.png_bytes) &&
                                  !memcmp(cold.rgba, kept->rgba, cold.rgba_bytes);
                litryn_effect_pixels_release(s->allocator, &cold);
                REQUIRE(same);
            }
            entries[i].generation = c->generation;
            ++entries[i].block->references;
            ++c->hits;
            *out = entries[i].block;
            return LITRYN_OK;
        }
    }
    /* Kept pixels are the cache owner's memory; a scene's own are charged to the scene. */
    const litryn_allocator a = c ? c->allocator : s->allocator;
    effect_block *b = NULL;
    TRY(litryn_allocate(a, sizeof(*b), _Alignof(effect_block), (void **)&b));
    *b = (effect_block){.references = 1, .allocator = a};
    litryn_result r = effect_render(a, items, grid, rgb, opacity, feather, &b->pixels);
    r = r == LITRYN_OK ? litryn_resource_digest(b->pixels.png, b->pixels.png_bytes, b->digest) : r;
    if (r != LITRYN_OK)
    {
        litryn_effect_pixels_release(a, &b->pixels);
        litryn_deallocate(a, b, sizeof(*b), _Alignof(effect_block));
        return r;
    }
    if (c)
    {
        ++c->misses;
        const size_t bytes = b->pixels.rgba_bytes + b->pixels.png_bytes;
        effect_entry e = {.key_length = key->length, .generation = c->generation, .block = b};
        if (bytes <= c->limit - c->bytes &&
            litryn_allocate(c->allocator, key->length, 1, (void **)&e.key) == LITRYN_OK)
        {
            memcpy(e.key, key->data, key->length);
            ++b->references;
            if (litryn_vector_append(&c->entries, &e, 1) == LITRYN_OK)
            {
                c->bytes += bytes;
            }
            else
            {
                --b->references;
                litryn_deallocate(c->allocator, e.key, e.key_length, 1);
            }
        }
    }
    *out = b;
    return LITRYN_OK;
}

/* A hard shade (blur 0) as vector, exactly: the image record open_group left at `slot` becomes a
 * scope moved by the shade's offset at its opacity, holding a copy of the group's content as
 * painted (from its inner scope on), each fill and stroke in the shade's paint (its ink, of any
 * space), each image the rectangle of what shows of it, each scope's clip, opacity and transform
 * kept and its blend dropped (a blend changes colour, never alpha), the text of its frames' lines
 * (`text`, text_copies) after every record that precedes each line, as the raster reads it. One
 * flat colour through the same scopes is the content's coverage, the raster's own formula without
 * the blur. Every copy stands before the group's own lines, as its slot does, so no line of the
 * group paints inside it, and no copy is a figure. Every later record moves along; each copy that
 * paints takes a source of its own, so nothing selects it as the object. */
static litryn_result shade_vector(paint_stream *t, size_t slot,
                                  const litryn_publishing_shade *shade, const litryn_vector *text)
{
    litryn_native_scene *s = t->s;
    const size_t first = t->shade_inner, end = s->graphics.length;
    REQUIRE(slot < first && first < end);
    const litryn_text_svg_graphic *letters = text->data;
    REQUIRE(text->length <= SIZE_MAX - (end - first + 1));
    /* The copies, the text's among them, then the scope's close. */
    const size_t added = end - first + text->length + 1;
    size_t counted = 0;
    TRY(records(s, added, &counted));
    TRY(charge(s, added));
    REQUIRE(end <= SIZE_MAX - added);
    TRY(litryn_vector_reserve(&s->graphics, end + added));
    litryn_text_svg_graphic *all = s->graphics.data;
    memmove(all + slot + 1 + added, all + slot + 1, (end - slot - 1) * sizeof(*all));
    s->graphics.length = end + added;
    const size_t from = first + added; /* The content, moved. */
    const litryn_text_svg_graphic waiting = all[slot];
    size_t letter = 0, at = slot + 1;
    for (size_t i = 0; i < end - first; ++i)
    {
        litryn_text_svg_graphic copy = all[from + i];
        for (; letter < text->length && letters[letter].before_line < copy.before_line; ++letter)
        {
            litryn_text_svg_graphic glyph = letters[letter];
            memcpy(glyph.rgb, shade->rgb, sizeof(glyph.rgb));
            glyph.ink = shade->ink;
            glyph.source = t->next_source++;
            glyph.before_line = waiting.before_line;
            glyph.omitted = waiting.omitted;
            all[at++] = glyph;
        }
        if (copy.op == LITRYN_TEXT_SVG_OPEN)
        {
            REQUIRE(!copy.scope.mask);
            copy.scope.blend = LITRYN_PUBLISHING_BLEND_NORMAL;
            copy.scope.isolated = false;
            copy.scope.figure = copy.scope.figure_story = 0;
            memset(copy.scope.figure_story_id, 0, sizeof(copy.scope.figure_story_id));
        }
        else if (copy.op == LITRYN_TEXT_SVG_PAINT)
        {
            if (copy.image.encoded)
            {
                /* What shows of an opaque image: its window over its rectangle. */
                const litryn_text_svg_image *im = &copy.image;
                int64_t r[4];
                for (size_t k = 0; k < 2; ++k)
                {
                    r[k] = im->clip[k] > im->image[k] ? im->clip[k] : im->image[k];
                    r[k + 2] =
                        im->clip[k + 2] < im->image[k + 2] ? im->clip[k + 2] : im->image[k + 2];
                }
                copy.image = (litryn_text_svg_image){0};
                copy.left = r[0];
                copy.top = r[1];
                copy.right = r[2] > r[0] ? r[2] : r[0];
                copy.bottom = r[3] > r[1] ? r[3] : r[1];
                copy.path = NULL;
                copy.path_count = copy.outline_count = 0;
            }
            memcpy(copy.rgb, shade->rgb, sizeof(copy.rgb));
            copy.ink = shade->ink;
            copy.gradient = (litryn_text_svg_gradient){0};
            copy.overprint = false;
            copy.source = t->next_source++;
        }
        copy.before_line = waiting.before_line;
        copy.figure = false;
        all[at++] = copy;
    }
    REQUIRE(letter == text->length && at == slot + added);
    litryn_text_svg_graphic *open = &all[slot];
    *open = (litryn_text_svg_graphic){.op = LITRYN_TEXT_SVG_OPEN,
                                      .page = waiting.page,
                                      .before_line = waiting.before_line,
                                      .figure = waiting.figure,
                                      .omitted = waiting.omitted};
    open->scope = (litryn_text_svg_scope){.matrix = litryn_affine_identity(),
                                          .opacity = shade->opacity_fixed};
    open->scope.matrix.e = shade->offset_units[0];
    open->scope.matrix.f = shade->offset_units[1];
    all[slot + added] = (litryn_text_svg_graphic){.op = LITRYN_TEXT_SVG_CLOSE,
                                                  .page = waiting.page,
                                                  .before_line = waiting.before_line,
                                                  .figure = waiting.figure,
                                                  .omitted = waiting.omitted};
    /* What is held past the slot moved along. */
    for (unsigned k = 0; k < t->open_count; ++k)
    {
        t->open[k] += t->open[k] > slot ? added : 0;
    }
    for (unsigned k = 0; k <= LITRYN_PUBLISHING_SHADES; ++k)
    {
        t->shade_images[k] +=
            t->shade_images[k] != SIZE_MAX && t->shade_images[k] > slot ? added : 0;
    }
    t->shade_inner += added;
    return LITRYN_OK;
}

/* Where items paint, in raster space: every point of every outline through its map, and a
 * stroke's widened by five of its widths there (a miter at limit 4, a square cap, an outside
 * stroke twice as wide: the graph's reach), the width mapped by |a| + |b|, which no round pen's
 * scale exceeds, or by |a| + |b| + |c| + |d| for a pen the map skews, which bounds its ellipse's
 * reach along either axis. *any is false when nothing paints. */
static litryn_result items_bounds(const litryn_vector *items, int64_t box[4], bool *any)
{
    static const size_t points[] = {1, 1, 2, 3, 0};
    const litryn_effect_item *all = items->data;
    *any = false;
    box[0] = box[1] = INT64_MAX;
    box[2] = box[3] = INT64_MIN;
    for (size_t i = 0; i < items->length; ++i)
    {
        const litryn_effect_item *it = &all[i];
        if (it->op == LITRYN_EFFECT_OPEN || it->op == LITRYN_EFFECT_CLOSE)
        {
            continue; /* A clip only takes away. */
        }
        litryn_u64 reach = 0;
        if (it->op == LITRYN_EFFECT_STROKE)
        {
            const litryn_u64 a = (litryn_u64)(it->matrix.a < 0 ? -it->matrix.a : it->matrix.a);
            litryn_u64 b = (litryn_u64)(it->matrix.b < 0 ? -it->matrix.b : it->matrix.b);
            if (!litryn_effect_round_pen(&it->matrix))
            {
                const litryn_u64 c = (litryn_u64)(it->matrix.c < 0 ? -it->matrix.c : it->matrix.c);
                const litryn_u64 d = (litryn_u64)(it->matrix.d < 0 ? -it->matrix.d : it->matrix.d);
                REQUIRE(b + c >= b && b + c + d >= b + c);
                b += c + d;
            }
            litryn_u64 rest = 0;
            REQUIRE(it->width >= 0 && it->width <= (INT64_C(1) << 44) && a + b >= a);
            TRY(litryn_integer_product_ratio(5 * (litryn_u64)it->width, a + b, LITRYN_AFFINE_ONE,
                                             &reach, &rest));
            reach += 1;
            REQUIRE(reach < (UINT64_C(1) << 60));
        }
        for (size_t k = 0; k < it->count; ++k)
        {
            const litryn_path_segment *seg = &it->path[k];
            REQUIRE((unsigned)seg->verb <= LITRYN_PATH_CLOSE);
            for (size_t q = 0; q < points[seg->verb]; ++q)
            {
                int64_t x, y;
                REQUIRE(seg->x[q] > -(INT64_C(1) << 60) && seg->x[q] < (INT64_C(1) << 60) &&
                        seg->y[q] > -(INT64_C(1) << 60) && seg->y[q] < (INT64_C(1) << 60) &&
                        it->dx > -(INT64_C(1) << 60) && it->dx < (INT64_C(1) << 60) &&
                        it->dy > -(INT64_C(1) << 60) && it->dy < (INT64_C(1) << 60));
                TRY(litryn_affine_apply(&it->matrix, seg->x[q] + it->dx, seg->y[q] + it->dy, &x,
                                        &y));
                REQUIRE(x > -(INT64_C(1) << 60) && x < (INT64_C(1) << 60) &&
                        y > -(INT64_C(1) << 60) && y < (INT64_C(1) << 60));
                const int64_t r = (int64_t)reach;
                box[0] = x - r < box[0] ? x - r : box[0];
                box[1] = y - r < box[1] ? y - r : box[1];
                box[2] = x + r > box[2] ? x + r : box[2];
                box[3] = y + r > box[3] ? y + r : box[3];
                *any = true;
            }
        }
    }
    return LITRYN_OK;
}

/* A waiting image record with nothing to show: an empty scope instead, its close after it. */
static litryn_result slot_empty(paint_stream *t, size_t slot)
{
    litryn_native_scene *s = t->s;
    size_t counted = 0;
    TRY(records(s, 1, &counted));
    TRY(litryn_vector_reserve(&s->graphics, s->graphics.length + 1));
    litryn_text_svg_graphic *all = s->graphics.data;
    const size_t end = s->graphics.length;
    memmove(all + slot + 2, all + slot + 1, (end - slot - 1) * sizeof(*all));
    s->graphics.length = end + 1;
    const litryn_text_svg_graphic waiting = all[slot];
    all[slot] = (litryn_text_svg_graphic){.op = LITRYN_TEXT_SVG_OPEN,
                                          .page = waiting.page,
                                          .before_line = waiting.before_line,
                                          .figure = waiting.figure,
                                          .omitted = waiting.omitted};
    all[slot].scope =
        (litryn_text_svg_scope){.matrix = litryn_affine_identity(), .opacity = LITRYN_AFFINE_ONE};
    all[slot + 1] = (litryn_text_svg_graphic){.op = LITRYN_TEXT_SVG_CLOSE,
                                              .page = waiting.page,
                                              .before_line = waiting.before_line,
                                              .figure = waiting.figure,
                                              .omitted = waiting.omitted};
    for (unsigned k = 0; k < t->open_count; ++k)
    {
        t->open[k] += t->open[k] > slot;
    }
    for (unsigned k = 0; k <= LITRYN_PUBLISHING_SHADES; ++k)
    {
        t->shade_images[k] += t->shade_images[k] != SIZE_MAX && t->shade_images[k] > slot;
    }
    t->shade_inner += 1;
    return LITRYN_OK;
}

/* A waiting image record placed in page space, inside a scope whose map is `inverse` (the page's
 * back to the parent's coordinates): the scope opens before it and closes after it. */
static litryn_result slot_wrap(paint_stream *t, size_t slot, const litryn_affine *inverse)
{
    litryn_native_scene *s = t->s;
    size_t counted = 0;
    TRY(records(s, 2, &counted));
    TRY(litryn_vector_reserve(&s->graphics, s->graphics.length + 2));
    litryn_text_svg_graphic *all = s->graphics.data;
    const size_t end = s->graphics.length;
    memmove(all + slot + 3, all + slot + 1, (end - slot - 1) * sizeof(*all));
    s->graphics.length = end + 2;
    const litryn_text_svg_graphic image = all[slot];
    all[slot] = (litryn_text_svg_graphic){.op = LITRYN_TEXT_SVG_OPEN,
                                          .page = image.page,
                                          .before_line = image.before_line,
                                          .figure = image.figure,
                                          .omitted = image.omitted};
    all[slot].scope = (litryn_text_svg_scope){.matrix = *inverse, .opacity = LITRYN_AFFINE_ONE};
    all[slot + 1] = image;
    all[slot + 2] = (litryn_text_svg_graphic){.op = LITRYN_TEXT_SVG_CLOSE,
                                              .page = image.page,
                                              .before_line = image.before_line,
                                              .figure = image.figure,
                                              .omitted = image.omitted};
    for (unsigned k = 0; k < t->open_count; ++k)
    {
        t->open[k] += t->open[k] > slot ? 2 : 0;
    }
    for (unsigned k = 0; k <= LITRYN_PUBLISHING_SHADES; ++k)
    {
        size_t *at = &t->shade_images[k];
        *at += *at == SIZE_MAX ? 0 : *at > slot ? 2 : *at == slot ? 1 : 0;
    }
    t->shade_inner += 2;
    return LITRYN_OK;
}

/* A blurred shade in an ink no sRGB image holds (CMYK, Lab, a spot) or in a gradient: its image
 * becomes a mask (alpha) over a rectangle filled with the ink, so the PDF prints the ink through a
 * soft mask of the effect's alpha and SVG shows the ink's preview through the same alpha, which is
 * what the image of the preview showed. A gradient fills that rectangle, the effect's pixels' box,
 * which is its geometry: its angle and stops span the box as a filled shape's span its bounds, in
 * the coordinates the image stands in (page space, or the parent's, which at most moves). In page
 * space (`inverse` set) the whole is inside a scope back to the parent's coordinates. */
static litryn_result slot_inked(paint_stream *t, size_t slot, const litryn_publishing_shade *shade,
                                const litryn_affine *inverse)
{
    litryn_native_scene *s = t->s;
    const size_t wrap = inverse ? 1 : 0, added = 5 + 2 * wrap;
    size_t counted = 0;
    TRY(records(s, added, &counted));
    TRY(litryn_vector_reserve(&s->graphics, s->graphics.length + added));
    litryn_text_svg_graphic *all = s->graphics.data;
    const size_t end = s->graphics.length;
    memmove(all + slot + 1 + added, all + slot + 1, (end - slot - 1) * sizeof(*all));
    s->graphics.length = end + added;
    const litryn_text_svg_graphic image = all[slot];
    const litryn_text_svg_graphic base = {.page = image.page,
                                          .before_line = image.before_line,
                                          .figure = image.figure,
                                          .omitted = image.omitted};
    const unsigned mask = ++t->masks;
    size_t at = slot;
    if (wrap)
    {
        all[at] = base;
        all[at].op = LITRYN_TEXT_SVG_OPEN;
        all[at++].scope = (litryn_text_svg_scope){.matrix = *inverse, .opacity = LITRYN_AFFINE_ONE};
    }
    all[at] = base;
    all[at].op = LITRYN_TEXT_SVG_MASK_OPEN;
    all[at++].source = mask - 1; /* Its ordinal until the page's records are in order. */
    all[at++] = image;
    all[at] = base;
    all[at++].op = LITRYN_TEXT_SVG_MASK_CLOSE;
    all[at] = base;
    all[at].op = LITRYN_TEXT_SVG_OPEN;
    all[at++].scope = (litryn_text_svg_scope){.matrix = litryn_affine_identity(),
                                              .opacity = LITRYN_AFFINE_ONE,
                                              .mask = mask,
                                              .ink_group = true};
    litryn_text_svg_graphic fill = base;
    fill.op = LITRYN_TEXT_SVG_PAINT;
    fill.source = t->next_source++;
    fill.left = image.left;
    fill.top = image.top;
    fill.right = image.right;
    fill.bottom = image.bottom;
    memcpy(fill.rgb, shade->rgb, sizeof(fill.rgb));
    fill.ink = shade->ink;
    record_gradient(&shade->gradient, &fill.gradient);
    all[at++] = fill;
    all[at] = base;
    all[at++].op = LITRYN_TEXT_SVG_CLOSE;
    if (wrap)
    {
        all[at] = base;
        all[at++].op = LITRYN_TEXT_SVG_CLOSE;
    }
    for (unsigned k = 0; k < t->open_count; ++k)
    {
        t->open[k] += t->open[k] > slot ? added : 0;
    }
    for (unsigned k = 0; k <= LITRYN_PUBLISHING_SHADES; ++k)
    {
        size_t *held = &t->shade_images[k];
        *held += *held == SIZE_MAX ? 0 : *held > slot ? added : *held == slot ? 1 + wrap : 0;
    }
    t->shade_inner += added;
    return LITRYN_OK;
}

/* A shaded group's effects, now that its content is painted: each one's pixels, kept by the
 * scene, into the image record open_group left for it. In its parent's coordinates (a shadow moved
 * by its offset, in page space since the parent at most moves), its bounds the graph's and, with a
 * frame's text, also where that text and the rest paint (items_bounds); or, drawn in page space
 * (shade_device), bounded by what it paints there, each image placed in page space through a scope
 * back to the parent's coordinates and a hard shade's offset taken back with it. Each effect's
 * pixels, and its page's, are within their limits or refused at the option (problem 3133), as is
 * content past the raster's edges. A blurred shade in CMYK, Lab or a spot prints its ink through a
 * mask of its pixels (slot_inked). Records move only once the raster is done, since its items
 * point into them. */
static litryn_result shade_paint(paint_stream *t, const litryn_publishing_node *node)
{
    litryn_native_scene *s = t->s;
    const litryn_publishing_effect *e = &node->effect;
    if (t->shade_refused != LITRYN_PUBLISHING_HINT_NONE)
    {
        return effect_refused(t, shade_at(e), t->shade_refused);
    }
    litryn_affine inverse = litryn_affine_identity();
    if (t->shade_device && litryn_affine_invert(&t->shade_map, &inverse) != LITRYN_OK)
    {
        return effect_refused(t, shade_at(e), LITRYN_PUBLISHING_HINT_EFFECT_PLACE);
    }
    litryn_vector items, boxes, key = {0}, copies = {0};
    shade_text text = {0};
    const bool hard =
        (e->shade[LITRYN_PUBLISHING_SHADOW].present && e->shade[LITRYN_PUBLISHING_SHADOW].hard) ||
        (e->shade[LITRYN_PUBLISHING_GLOW].present && e->shade[LITRYN_PUBLISHING_GLOW].hard);
    TRY(litryn_vector_init(&items, s->allocator, sizeof(litryn_effect_item),
                           _Alignof(litryn_effect_item)));
    litryn_result r = litryn_vector_init(&boxes, s->allocator, sizeof(litryn_path_segment),
                                         _Alignof(litryn_path_segment));
    r = r == LITRYN_OK ? litryn_vector_init(&key, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? litryn_vector_init(&text.glyphs, s->allocator, sizeof(litryn_path_segment),
                                            _Alignof(litryn_path_segment))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_init(&copies, s->allocator, sizeof(litryn_text_svg_graphic),
                                            _Alignof(litryn_text_svg_graphic))
                       : r;
    r = r == LITRYN_OK ? shade_items(t, e, &text, &items, &boxes) : r;
    /* A hard shade's copy of the text, made while the outlines are read. */
    r = r == LITRYN_OK && hard && text.from < text.to ? text_copies(t, &text, &copies) : r;
    int64_t bounds[4];
    memcpy(bounds, e->shade_bounds, sizeof(bounds));
    bool any = !t->shade_device && (bounds[0] || bounds[1] || bounds[2] || bounds[3]);
    if (r == LITRYN_OK && (e->shade_text || t->shade_device))
    {
        int64_t ink[4];
        bool inked = false;
        r = items_bounds(&items, ink, &inked);
        const int64_t slack = LITRYN_AFFINE_ONE / 1200 + 1;
        for (size_t k = 0; r == LITRYN_OK && inked && k < 4; ++k)
        {
            const int64_t v = ink[k] + (k < 2 ? -slack : slack);
            bounds[k] = !any    ? v
                        : k < 2 ? (v < bounds[k] ? v : bounds[k])
                                : (v > bounds[k] ? v : bounds[k]);
        }
        any = any || inked;
    }
    if (t->pixels_page != t->page)
    {
        t->pixels_page = t->page;
        t->page_pixels = 0;
    }
    for (unsigned which = 0; r == LITRYN_OK && which <= LITRYN_PUBLISHING_SHADES; ++which)
    {
        /* Shadow, glow, then a feather's mask: white, unmoved, at its own blur. */
        const bool feather = which == LITRYN_PUBLISHING_SHADES;
        const litryn_publishing_shade none = {.rgb = {255, 255, 255},
                                              .opacity_fixed = LITRYN_AFFINE_ONE,
                                              .blur_units = e->feather_units,
                                              .binding = e->feather_binding};
        const litryn_publishing_shade *shade = feather ? &none : &e->shade[which];
        if (t->shade_images[which] == SIZE_MAX || shade->hard || !any)
        {
            continue;
        }
        litryn_effect_grid grid;
        r = litryn_effect_plan(bounds, shade->blur_units, &grid);
        if (r == LITRYN_ERROR_LIMIT ||
            (r == LITRYN_OK &&
             (t->page_pixels += (litryn_u64)grid.width * grid.height) > LITRYN_EFFECT_PAGE_PIXELS))
        {
            r = effect_refused(t, shade->binding, LITRYN_PUBLISHING_HINT_EFFECT_SIZE);
            break;
        }
        r = r == LITRYN_OK ? litryn_vector_reserve(&s->effects, s->effects.length + 1) : r;
        effect_block *block = NULL;
        r = r == LITRYN_OK ? effect_pixels(s, &items, &grid, shade->rgb, shade->opacity_fixed,
                                           feather, &key, &block)
                           : r;
        if (r == LITRYN_ERROR_LIMIT && !s->limited)
        {
            /* More outline than the raster takes (LITRYN_EFFECT_EDGES). */
            r = effect_refused(t, shade->binding, LITRYN_PUBLISHING_HINT_EFFECT_SIZE);
        }
        if (r != LITRYN_OK)
        {
            break;
        }
        r = litryn_vector_append(&s->effects, &block, 1); /* Reserved: it cannot fail. */
        if (r != LITRYN_OK)
        {
            block_release(block);
            break;
        }
        const litryn_effect_pixels px = block->pixels;
        int64_t box[4];
        litryn_text_svg_graphic *g =
            (litryn_text_svg_graphic *)s->graphics.data + t->shade_images[which];
        r = litryn_effect_place(&grid, box);
        memcpy(g->image.digest, block->digest, sizeof(block->digest));
        for (size_t k = 0; r == LITRYN_OK && k < 4; ++k)
        {
            box[k] += shade->offset_units[k % 2];
        }
        if (r != LITRYN_OK)
        {
            break;
        }
        g->left = g->image.clip[0] = g->image.image[0] = box[0];
        g->top = g->image.clip[1] = g->image.image[1] = box[1];
        g->right = g->image.clip[2] = g->image.image[2] = box[2];
        g->bottom = g->image.clip[3] = g->image.image[3] = box[3];
        g->image.encoded = px.png;
        g->image.bytes = px.png_bytes;
        g->image.rgba = px.rgba;
        g->image.pixel_bytes = px.rgba_bytes;
        g->image.width = grid.width;
        g->image.height = grid.height;
        g->image.format = LITRYN_TEXT_SVG_PNG;
        g->image.interpolate = true;
    }
    litryn_vector_destroy(&items);
    litryn_vector_destroy(&boxes);
    litryn_vector_destroy(&key);
    shade_text_release(s, &text);
    /* Now records may move: the feather's slot, then the glow's, then the shadow's, so each lower
     * slot stays where it was. Hard shades are copies, the glow's first; one in page space moves by
     * its offset taken back into the parent's coordinates. */
    for (unsigned which = LITRYN_PUBLISHING_SHADES + 1; r == LITRYN_OK && which-- > 0;)
    {
        const bool feather = which == LITRYN_PUBLISHING_SHADES;
        const size_t slot = t->shade_images[which];
        if (slot == SIZE_MAX)
        {
            continue;
        }
        if (!feather && e->shade[which].hard)
        {
            litryn_publishing_shade moved = e->shade[which];
            if (t->shade_device)
            {
                const litryn_affine back = {inverse.a, inverse.b, inverse.c, inverse.d, 0, 0};
                r = litryn_affine_apply(&back, moved.offset_units[0], moved.offset_units[1],
                                        &moved.offset_units[0], &moved.offset_units[1]);
            }
            r = r == LITRYN_OK ? shade_vector(t, slot, &moved, &copies) : r;
        }
        else if (!any)
        {
            r = slot_empty(t, slot); /* Nothing painted (text with no ink): nothing to shade. */
        }
        else if (!feather && e->shade[which].device)
        {
            r = slot_inked(t, slot, &e->shade[which], t->shade_device ? &inverse : NULL);
        }
        else if (t->shade_device)
        {
            r = slot_wrap(t, slot, &inverse);
        }
    }
    litryn_vector_destroy(&copies);
    return r;
}

static litryn_result line_figures(paint_stream *t, size_t at, size_t sorted);

/* Records [from, end) ordered by page, then the line each precedes: stable, so a figure's records
 * stay contiguous and after what was already there. */
static litryn_result sort_records(litryn_native_scene *s, size_t from)
{
    litryn_text_svg_graphic *all = s->graphics.data;
    for (size_t i = from + 1; i < s->graphics.length; ++i)
    {
        TRY(charge(s, 1));
        size_t j = i;
        if (all[j - 1].page < all[j].page ||
            (all[j - 1].page == all[j].page && all[j - 1].before_line <= all[j].before_line))
        {
            continue;
        }
        const litryn_text_svg_graphic held = all[i];
        while (j > from &&
               (all[j - 1].page > held.page ||
                (all[j - 1].page == held.page && all[j - 1].before_line > held.before_line)))
        {
            TRY(charge(s, 1));
            all[j] = all[j - 1];
            --j;
        }
        all[j] = held;
    }
    return LITRYN_OK;
}

/* The figures and objects set in a shaded group's text, painted inside it before its effects are
 * computed, so the effects cover them as they cover the rest of what the group paints: each where
 * collect_figures would paint it, after every record that precedes its line (the records sorted
 * as collect_figures sorts them, so in the same scopes), its line marked so it paints once. Only
 * records past the group's open scopes move, so every held index stays. */
static litryn_result shade_figures(paint_stream *t)
{
    litryn_native_scene *s = t->s;
    litryn_native_scene_line *lines = s->lines.data;
    const size_t from =
        ((const litryn_text_svg_graphic *)s->graphics.data)[t->shade_inner].before_line;
    const size_t to = t->before, page = t->page, start = s->graphics.length;
    const unsigned masks = t->masks;
    const bool non_printing = t->non_printing;
    REQUIRE(from <= to && to <= s->lines.length);
    for (size_t at = from; at < to; ++at)
    {
        TRY(line_figures(t, at, 0));
        lines[at].figured = true;
    }
    t->before = to;
    t->page = page;
    t->masks = masks > t->masks ? masks : t->masks;
    t->non_printing = non_printing;
    return s->graphics.length == start ? LITRYN_OK : sort_records(s, t->shade_inner);
}

/* Close what open_group opened: one scope, and a fitted group's second; a shaded group's effects
 * then its outer scope, its text's figures and objects painted first (shade_figures). */
static litryn_result close_group(paint_stream *t, const litryn_publishing_node *node)
{
    if (group_shaded(node))
    {
        TRY(shade_figures(t));
    }
    if (node->effect.fit != LITRYN_PUBLISHING_FIT_NONE)
    {
        TRY(stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL));
    }
    TRY(stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL));
    if (!group_shaded(node))
    {
        return LITRYN_OK;
    }
    TRY(shade_paint(t, node));
    t->shading = false;
    if (node->effect.has_feather)
    {
        TRY(stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL));
    }
    return stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL);
}

/* A neutral group opens nothing. */
static bool group_has_scope(const litryn_publishing_node *node)
{
    return !litryn_publishing_effect_is_neutral(&node->effect);
}

/* A leaf with effects paints as the single child of a group with those effects, so the two cannot
 * differ; a neutral leaf opens nothing. */
static litryn_result leaf_open(paint_stream *t, const litryn_publishing_node *node, unsigned depth)
{
    return group_has_scope(node) ? open_group(t, node, depth) : LITRYN_OK;
}

static litryn_result leaf_close(paint_stream *t, const litryn_publishing_node *node)
{
    return group_has_scope(node) ? close_group(t, node) : LITRYN_OK;
}

/* What an artwork use's inputs, recorded as overrides, make of a leaf, for this use alone. */
static void placed_graphic(const litryn_publishing_view *model,
                           const litryn_publishing_placement *placement,
                           const litryn_publishing_node *node, unsigned side,
                           litryn_publishing_graphic *row)
{
    for (size_t k = 0; placement && k < placement->override_count; ++k)
    {
        const litryn_publishing_placement_override *o =
            &model->placement_overrides[placement->first_override + k];
        if (o->target != (size_t)(node - model->nodes) || !litryn_publishing_override_on(o, side))
        {
            continue;
        }
        for (size_t field = 0; field < 4; ++field)
        {
            if (o->specified & (1u << field))
            {
                row->lengths[field] = o->lengths[field];
            }
        }
        if (o->specified & (1u << 4))
        {
            row->rgb[0] = o->rgb[0];
            row->rgb[1] = o->rgb[1];
            row->rgb[2] = o->rgb[2];
            row->ink = o->ink;
            row->gradient = o->gradient;
        }
        if (o->specified & (1u << 5))
        {
            row->stroke_rgb[0] = o->stroke_rgb[0];
            row->stroke_rgb[1] = o->stroke_rgb[1];
            row->stroke_rgb[2] = o->stroke_rgb[2];
            row->stroke_ink = o->stroke_ink;
            row->stroke_gradient = o->stroke_gradient;
        }
    }
}

#if LITRYN_NATIVE_RASTER
static void placed_image(const litryn_publishing_view *model,
                         const litryn_publishing_placement *placement,
                         const litryn_publishing_node *node, unsigned side,
                         litryn_publishing_image *row)
{
    for (size_t k = 0; placement && k < placement->override_count; ++k)
    {
        const litryn_publishing_placement_override *o =
            &model->placement_overrides[placement->first_override + k];
        if (o->target != (size_t)(node - model->nodes) || !litryn_publishing_override_on(o, side))
        {
            continue;
        }
        for (size_t field = 0; field < 4; ++field)
        {
            if (o->specified & (1u << field))
            {
                row->lengths[field] = o->lengths[field];
            }
        }
    }
}
#endif

/* An \artwork's own tree, in order, with no page of its own: it paints where it is used. */
/* The side of the page being painted (LANGUAGE_12 §7), which picks a decoration's box by side. */
static unsigned stream_side(const paint_stream *t)
{
    return t->page < t->model->page_count ? t->model->pages[t->page].side : 0u;
}

static litryn_result paint_artwork_placed(paint_stream *t, size_t owner, unsigned depth,
                                          const litryn_publishing_placement *placement)
{
    return paint_artwork_part(t, owner, depth, placement, LITRYN_PUBLISHING_LAYER_DEFAULT);
}

/* The paint position plus one of the text row showing frame `at` of this use on the page being
 * painted, which its own box among the artwork's leaves is stamped with, as a frame's own paint
 * is with its frame's: zero when none shows it (a `\\body` frame without a body, no use). The
 * rows come page by page, each page's by use and then by frame (placement_instances), so one
 * search finds it. */
static size_t artwork_frame(const paint_stream *t, const litryn_publishing_placement *placement,
                            size_t at)
{
    const litryn_publishing_view *model = t->model;
    if (!placement)
    {
        return 0;
    }
    const size_t use = (size_t)(placement - model->placements);
    size_t low = 0, high = model->instance_count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        const litryn_publishing_instance *row = &model->instances[middle];
        const bool before =
            row->page != t->page
                ? row->page < t->page
                : (row->placement != use ? row->placement < use : row->resolved.node < at);
        if (before)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    if (low == model->instance_count)
    {
        return 0;
    }
    const litryn_publishing_instance *row = &model->instances[low];
    return row->page == t->page && row->placement == use && row->resolved.node == at &&
                   row->frame < model->frame_count
               ? model->frames[row->frame].paint + 1u
               : 0;
}

/* An artwork's leaves in order; with `part` a document layer, only its top-level children on
 * that layer (litryn_publishing_layer.part), so that it paints layer by layer. */
static litryn_result paint_artwork_part(paint_stream *t, size_t owner, unsigned depth,
                                        const litryn_publishing_placement *placement, unsigned part)
{
    const litryn_publishing_view *model = t->model;
    REQUIRE(depth <= LITRYN_PUBLISHING_GROUP_DEPTH && owner < model->owner_count);
    const litryn_publishing_owner *o = &model->owners[owner];
    size_t open[LITRYN_PUBLISHING_GROUP_DEPTH];
    size_t count = 0;
    for (size_t at = o->first; at < o->end; ++at)
    {
        TRY(charge(t->s, 1));
        while (count && at >= model->nodes[open[count - 1]].end)
        {
            --count;
            TRY(close_group(t, &model->nodes[open[count]]));
        }
        const litryn_publishing_node *node = &model->nodes[at];
        if (part != LITRYN_PUBLISHING_LAYER_DEFAULT && node->parent == SIZE_MAX &&
            (node->layer == LITRYN_PUBLISHING_LAYER_DEFAULT ? (unsigned)model->default_layer
                                                            : node->layer) != part)
        {
            at = node->end - 1; /* Another layer's child, with its subtree. */
            continue;
        }
        if (node->kind == LITRYN_PUBLISHING_NODE_GROUP)
        {
            if (group_has_scope(node))
            {
                REQUIRE(count < LITRYN_PUBLISHING_GROUP_DEPTH);
                TRY(open_group(t, node, depth));
                open[count++] = at;
            }
        }
        else if (node->kind == LITRYN_PUBLISHING_NODE_INSTANCE)
        {
            const litryn_publishing_placement *inner = &model->placements[node->object];
            TRY(leaf_open(t, node, depth));
            TRY(paint_artwork_placed(t, inner->artwork, depth + 1, inner));
            TRY(leaf_close(t, node));
        }
        else if (node->kind == LITRYN_PUBLISHING_NODE_GRAPHIC)
        {
            litryn_publishing_graphic local = model->graphics[node->object];
            placed_graphic(model, placement, node, stream_side(t), &local);
            TRY(leaf_open(t, node, depth));
            TRY(paint_graphic(t, &local, t->next_source++));
            TRY(leaf_close(t, node));
        }
        else if (node->kind == LITRYN_PUBLISHING_NODE_TEXT)
        {
            /* A frame's own paint where it stands among the artwork's leaves, in its box as this
             * use resolves it (its inputs and a decoration's area); its text paints later, over
             * the artwork's leaves, as the use's items. */
            const litryn_publishing_furniture *item = &model->furniture[node->object];
            if (item->paint_box)
            {
                litryn_quantity_length lengths[4];
                memcpy(lengths, item->lengths, sizeof(lengths));
                for (size_t k = 0; placement && k < placement->override_count; ++k)
                {
                    const litryn_publishing_placement_override *local_override =
                        &model->placement_overrides[placement->first_override + k];
                    for (size_t field = 0;
                         local_override->target == at &&
                         litryn_publishing_override_on(local_override, stream_side(t)) && field < 4;
                         ++field)
                    {
                        if (local_override->specified & (1u << field))
                        {
                            lengths[field] = local_override->lengths[field];
                        }
                    }
                }
                /* Stamped with the frame of its text row, so Layers' Hide takes it with that
                 * text (litryn_text_svg_graphic.frame). */
                const size_t outer = t->frame;
                t->frame = artwork_frame(t, placement, at);
                const litryn_result painted = paint_frame_box(t, item->paint_box, lengths);
                t->frame = outer;
                TRY(painted);
            }
        }
        else if (node->kind == LITRYN_PUBLISHING_NODE_IMAGE)
        {
#if LITRYN_NATIVE_RASTER
            litryn_publishing_image local = model->images[node->object];
            placed_image(model, placement, node, stream_side(t), &local);
            TRY(leaf_open(t, node, depth));
            TRY(paint_image(t, &local, t->next_source++));
            TRY(leaf_close(t, node));
#else
            return LITRYN_ERROR_INVALID_ARGUMENT;
#endif
        }
    }
    while (count)
    {
        --count;
        TRY(close_group(t, &model->nodes[open[count]]));
    }
    return LITRYN_OK;
}

static litryn_result paint_artwork(paint_stream *t, size_t owner, unsigned depth)
{
    return paint_artwork_placed(t, owner, depth, NULL);
}

#if LITRYN_NATIVE_RASTER
/* A figure's story id, copied into its scope: the scene outlives the graph that named it. */
static void figure_story_named(litryn_text_svg_scope *scope, const char *id)
{
    for (size_t i = 0; i + 1 < sizeof(scope->figure_story_id) && id[i]; ++i)
    {
        scope->figure_story_id[i] = id[i];
    }
}

static litryn_result figure_paint(paint_stream *t, const litryn_native_figure *figure,
                                  const litryn_glyph_geometry_line *line, size_t story,
                                  size_t index)
{
    const litryn_publishing_view *model = t->model;
    /* An object paragraph's box stands at its line's top; an inline object's on its baseline
     * where its cluster starts (LANGUAGE_12 §5). */
    litryn_layout_unit x = line->inline_origin;
    litryn_layout_unit y = line->block_start;
    if (figure->in_line)
    {
        litryn_layout_unit height;
        TRY(litryn_layout_from_length(figure->height, &height));
        x = figure->inline_start;
        y = line->baseline - height;
    }
    if (figure->margin)
    {
        x = figure->margin_x; /* In the page margin beside its anchor line (collect_figures). */
        y = figure->margin_y;
    }
    /* In a turned table cell, placed unturned and then turned with its line's glyphs: p stands at
     * place + axes(p - anchor), the map axes p + place - axes anchor (litryn_native_figure.axes).
     */
    litryn_affine turn = litryn_affine_identity();
    if (figure->axes[0] || figure->axes[1])
    {
        int64_t at[2];
        TRY(litryn_turn_apply(figure->axes, figure->anchor[0], figure->anchor[1], at));
        if ((at[0] < 0 && figure->place[0] > INT64_MAX + at[0]) ||
            (at[0] > 0 && figure->place[0] < INT64_MIN + at[0]) ||
            (at[1] < 0 && figure->place[1] > INT64_MAX + at[1]) ||
            (at[1] > 0 && figure->place[1] < INT64_MIN + at[1]))
        {
            return LITRYN_ERROR_LIMIT;
        }
        turn = (litryn_affine){.a = figure->axes[0],
                               .b = figure->axes[1],
                               .c = figure->axes[2],
                               .d = figure->axes[3],
                               .e = figure->place[0] - at[0],
                               .f = figure->place[1] - at[1]};
    }
    if (figure->artwork)
    {
        size_t owner = SIZE_MAX;
        for (size_t i = 0; i < model->owner_count && owner == SIZE_MAX; ++i)
        {
            if (model->owners[i].kind == LITRYN_PUBLISHING_OWNER_ARTWORK &&
                !strcmp(model->owners[i].id, figure->resource))
            {
                owner = i;
            }
        }
        REQUIRE(owner != SIZE_MAX);
        /* The artwork's origin is the top-left of the figure's box: one translation, once. */
        litryn_text_svg_scope scope = {.matrix = litryn_affine_identity(),
                                       .opacity = LITRYN_AFFINE_ONE,
                                       .figure_story = story,
                                       .figure = index == SIZE_MAX ? 0 : index + 1};
        figure_story_named(&scope, model->stories[story].id);
        scope.matrix.e = x;
        scope.matrix.f = y;
        const litryn_affine placed = scope.matrix;
        TRY(litryn_affine_multiply(&turn, &placed, &scope.matrix));
        TRY(stream_op(t, LITRYN_TEXT_SVG_OPEN, &scope));
        TRY(paint_artwork(t, owner, 0));
        return stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL);
    }
    /* The figure holds its file as the SHA-256 of the path (a PDF's first page and crop box). */
    const litryn_publishing_resource *declared = NULL;
    for (size_t i = 0; i < model->resource_count && !declared; ++i)
    {
        if (model->resources[i].pdf_page > 1 || model->resources[i].pdf_box)
        {
            continue;
        }
        const char *path = model->resources[i].path;
        unsigned char named[32];
        TRY(litryn_resource_digest((const unsigned char *)path, strlen(path), named));
        if (!memcmp(named, figure->resource, sizeof(named)))
        {
            declared = &model->resources[i];
        }
    }
    REQUIRE(declared);
    litryn_raster_image *selected = NULL;
    litryn_raster_view resource = {0};
    for (size_t at = 0; at < t->resource_count; ++at)
    {
        TRY(charge(t->s, 1));
        const litryn_raster_view candidate = litryn_raster_image_view(t->resources[at]);
        if (!memcmp(candidate.digest, declared->digest, sizeof(declared->digest)))
        {
            selected = t->resources[at];
            resource = candidate;
        }
    }
    REQUIRE(selected);
    /* Fitted into its box at the origin as its group fits it, then moved to the placed line. */
    const litryn_quantity_length box_size[2] = {figure->width, figure->height};
    litryn_publishing_image_box box;
    TRY(litryn_publishing_picture_materialize(box_size, declared,
                                              (litryn_publishing_image_fit)figure->fit,
                                              figure->align, figure->clip, &box));
    litryn_text_svg_scope tagged = {.matrix = turn,
                                    .opacity = LITRYN_AFFINE_ONE,
                                    .figure_story = story,
                                    .figure = index == SIZE_MAX ? 0 : index + 1};
    figure_story_named(&tagged, model->stories[story].id);
    TRY(stream_op(t, LITRYN_TEXT_SVG_OPEN, &tagged));
    litryn_text_svg_graphic paint = {.source = t->next_source++,
                                     .page = t->page,
                                     .before_line = t->before,
                                     .left = box.frame[0] + x,
                                     .top = box.frame[1] + y,
                                     .right = box.frame[2] + x,
                                     .bottom = box.frame[3] + y};
    image_record(&paint.image, &resource, declared);
    for (size_t i = 0; i < 4; ++i)
    {
        paint.image.clip[i] = box.clip[i] + (i % 2 ? y : x);
        paint.image.image[i] = box.image[i] + (i % 2 ? y : x);
    }
    TRY(litryn_raster_image_retain(selected));
    const litryn_result retained = litryn_vector_append(&t->s->images, &selected, 1);
    if (retained != LITRYN_OK)
    {
        litryn_raster_image_destroy(selected);
        return retained;
    }
    TRY(stream_add(t, &paint));
    TRY(resource.format == LITRYN_RASTER_SVG
            ? paint_drawing(t, resource.drawing, paint.image.clip, paint.image.image, paint.source)
            : LITRYN_OK);
    return stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL);
}
#endif

/* The scopes open where a figure's records will stand once collect_figures sorts them: after
 * every record of page `page` that precedes line `at`, among the first `sorted` records (those
 * the stream had before collect_figures; a figure's own records close what they open). Their
 * product, outermost first, maps the figure's line's coordinates to the page; a mask's body among
 * them has no such map here (`figure_masked`). */
static litryn_result figure_scopes(paint_stream *t, size_t page, size_t at, size_t sorted)
{
    const litryn_text_svg_graphic *all = t->s->graphics.data;
    litryn_affine maps[4 * LITRYN_PUBLISHING_GROUP_DEPTH + 9];
    unsigned masked[4 * LITRYN_PUBLISHING_GROUP_DEPTH + 9];
    size_t depth = 0;
    maps[0] = litryn_affine_identity();
    masked[0] = 0;
    for (size_t i = 0; i < sorted; ++i)
    {
        const litryn_text_svg_graphic *g = &all[i];
        if (g->page != page)
        {
            if (g->page > page)
            {
                break;
            }
            continue;
        }
        if (g->before_line > at)
        {
            break;
        }
        TRY(charge(t->s, 1));
        if (g->op == LITRYN_TEXT_SVG_OPEN || g->op == LITRYN_TEXT_SVG_MASK_OPEN)
        {
            REQUIRE(depth + 1 < sizeof(maps) / sizeof(maps[0]));
            maps[depth + 1] = maps[depth];
            if (g->op == LITRYN_TEXT_SVG_OPEN)
            {
                TRY(litryn_affine_multiply(&maps[depth], &g->scope.matrix, &maps[depth + 1]));
            }
            masked[depth + 1] = masked[depth] + (g->op == LITRYN_TEXT_SVG_MASK_OPEN);
            ++depth;
        }
        else if (g->op == LITRYN_TEXT_SVG_CLOSE || g->op == LITRYN_TEXT_SVG_MASK_CLOSE)
        {
            REQUIRE(depth);
            --depth;
        }
    }
    t->figure_map = maps[depth];
    t->figure_masked = masked[depth] != 0;
    return LITRYN_OK;
}

/* Scene line `at`'s figures and objects, each painted where layout placed it, its records before
 * the line. collect_figures passes the count of records sorted before it began, so a shaded group
 * in an artwork set there finds the scopes around its place (figure_scopes); shade_figures, which
 * paints inside the open group itself, passes none. */
static litryn_result line_figures(paint_stream *t, size_t at, size_t sorted)
{
    litryn_native_scene *s = t->s;
    const child *children = s->children.data;
    const litryn_native_scene_line *lines = s->lines.data;
    const child *owner = &children[lines[at].owner.story];
    const litryn_vector *figures = &owner->owner->figures;
    const litryn_native_figure *list = figures->data;
    for (size_t f = 0; f < figures->length; ++f)
    {
        if (list[f].line != lines[at].owner.local)
        {
            continue;
        }
#if LITRYN_NATIVE_RASTER
        const litryn_publishing_view *model = t->model;
        const litryn_glyph_geometry_line *line = &owner->display.lines[list[f].line];
        t->page = model->frames[owner->display.line_frames[list[f].line]].page;
        t->before = at;
        t->masks = 0;
        for (size_t k = 0; k < s->graphics.length; ++k)
        {
            const litryn_text_svg_graphic *g =
                (const litryn_text_svg_graphic *)s->graphics.data + k;
            t->masks += g->page == t->page && g->op == LITRYN_TEXT_SVG_MASK_OPEN;
        }
        t->figure_map = litryn_affine_identity();
        t->figure_masked = false;
        if (sorted && list[f].artwork)
        {
            TRY(figure_scopes(t, t->page, at, sorted));
        }
        t->figure = true;
        t->non_printing = lines[at].non_printing;
        /* A figure's ordinal counts the story's figures alone, as the editor's do; an anchored
         * visual has none. */
        size_t ordinal = 0;
        for (size_t k = 0; k < f; ++k)
        {
            ordinal += !list[k].anchored;
        }
        const litryn_result painted = figure_paint(t, &list[f], line, lines[at].owner.story,
                                                   list[f].anchored ? SIZE_MAX : ordinal);
        t->figure = t->non_printing = false;
        TRY(painted);
#else
        return LITRYN_ERROR_INVALID_ARGUMENT;
#endif
    }
    return LITRYN_OK;
}

/* Story-owned figures: each paints where layout placed its object line, after whatever already
 * paints at that place, so its own records stay together and inside its frame's scope; those in a
 * shaded group's text were painted with it (shade_figures). */
static litryn_result collect_figures(paint_stream *t)
{
    litryn_native_scene *s = t->s;
    const litryn_native_scene_line *lines = s->lines.data;
    const size_t sorted = s->graphics.length;
    for (size_t at = 0; at < s->lines.length; ++at)
    {
        TRY(charge(s, 1));
        TRY(lines[at].figured ? LITRYN_OK : line_figures(t, at, sorted));
    }
    TRY(sort_records(s, 0));
    litryn_text_svg_graphic *all = s->graphics.data;
    /* A mask's ordinal is its position in its page's stream, which that sort may have changed. */
    size_t page = SIZE_MAX;
    unsigned next = 0;
    unsigned ordinals[64] = {0};
    for (size_t i = 0; i < s->graphics.length; ++i)
    {
        if (all[i].page != page)
        {
            page = all[i].page;
            next = 0;
        }
        if (all[i].op == LITRYN_TEXT_SVG_MASK_OPEN)
        {
            if (next == 64 || all[i].source >= 64)
            {
                return LITRYN_ERROR_LIMIT;
            }
            ordinals[all[i].source] = ++next;
        }
        else if (all[i].op == LITRYN_TEXT_SVG_OPEN && all[i].scope.mask)
        {
            all[i].scope.mask = ordinals[all[i].scope.mask - 1];
        }
    }
    return LITRYN_OK;
}

/* A length that may be zero or negative, such as a place in a spread, in layout units. */
static litryn_result signed_units(litryn_quantity_length length, litryn_layout_unit *out)
{
    *out = 0;
    if (!length.absolute.numerator)
    {
        return length.em.numerator ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
    }
    const bool negative = length.absolute.negative;
    length.absolute.negative = false;
    TRY(litryn_layout_from_length(length, out));
    *out = negative ? -*out : *out;
    return LITRYN_OK;
}

/* Where each page of a spread stands when the editor's preview shows its pages side by side
 * (litryn_text_svg_spread_page), from its place in the spread and its paper; a page alone has kind
 * zero. A spread's pages are consecutive in page order, its first marked by the spread's call. */
static litryn_result spread_places(litryn_native_scene *s, const litryn_publishing_view *model)
{
    TRY(litryn_vector_reserve(&s->spreads, model->page_count));
    for (size_t p = 0; p < model->page_count;)
    {
        size_t end = p + 1;
        if (model->pages[p].in_spread && model->pages[p].spread.length)
        {
            while (end < model->page_count && model->pages[end].in_spread &&
                   !model->pages[end].spread.length)
            {
                ++end;
            }
        }
        if (end == p + 1)
        {
            const litryn_text_svg_spread_page alone = {0};
            TRY(litryn_vector_append(&s->spreads, &alone, 1));
            ++p;
            continue;
        }
        /* The box around its pages, then each page's place in it. */
        litryn_layout_unit low[2] = {INT64_MAX, INT64_MAX}, high[2] = {INT64_MIN, INT64_MIN};
        for (int pass = 0; pass < 2; ++pass)
        {
            litryn_layout_unit bottom = 0;
            for (size_t k = p; k < end; ++k)
            {
                TRY(charge(s, 1));
                const litryn_publishing_page *page = &model->pages[k];
                litryn_layout_unit at[2], size[2];
                TRY(signed_units(page->spread_at[0], &at[0]));
                TRY(signed_units(page->spread_at[1], &at[1]));
                TRY(litryn_layout_from_length(page->width, &size[0]));
                TRY(litryn_layout_from_length(page->height, &size[1]));
                if (!pass)
                {
                    for (size_t axis = 0; axis < 2; ++axis)
                    {
                        low[axis] = at[axis] < low[axis] ? at[axis] : low[axis];
                        high[axis] =
                            at[axis] + size[axis] > high[axis] ? at[axis] + size[axis] : high[axis];
                    }
                    continue;
                }
                const litryn_text_svg_spread_page place = {
                    .kind = k == p         ? 1
                            : k + 1 == end ? 3
                                           : 2,
                    .left = at[0] - low[0],
                    .half = (high[0] - low[0]) / 2,
                    .rise = k == p ? at[1] - low[1] : at[1] - bottom,
                    .tail = k + 1 == end ? high[1] - (at[1] + size[1]) : 0};
                bottom = at[1] + size[1];
                TRY(litryn_vector_append(&s->spreads, &place, 1));
            }
        }
        p = end;
    }
    return LITRYN_OK;
}

/* The ordered tree of every page, as paint: each group with an effect is one bracket around its
 * children, whose text lines are contiguous because they sort by paint position. */
static litryn_result collect_graphics(litryn_native_scene *s, const litryn_publishing_view *model,
                                      litryn_raster_image *const *resources, size_t resource_count)
{
#if !LITRYN_NATIVE_RASTER
    (void)resources;
    (void)resource_count;
    REQUIRE(!model->image_count);
#else
    TRY(litryn_vector_reserve(&s->images, model->image_count));
#endif
    /* Reserved at once and never grown, so every record may point into it. */
    TRY(litryn_vector_append(&s->paths, model->path_segments, model->path_segment_count));
    const litryn_native_scene_line *lines = s->lines.data;
    const child *children = s->children.data;
    paint_stream t = {.s = s,
                      .model = model,
                      .resources = resources,
                      .resource_count = resource_count,
                      .paths = s->paths.data,
                      .next_source = model->graphic_count + model->image_count,
                      .pixels_page = SIZE_MAX};
    for (size_t i = 0; i < s->children.length; ++i)
    {
        t.boxes |= children[i].owner &&
                   (children[i].owner->box_runs.length || children[i].owner->table_paints.length);
    }
    size_t row = 0;
    for (size_t page = 0; page < model->page_count; ++page)
    {
        t.page = page;
        t.masks = 0;
        size_t last = 0;
        bool painted = false;

        struct
        {
            unsigned depth;
            size_t node;
        } open[LITRYN_PUBLISHING_GROUP_DEPTH];

        size_t open_count = 0;
#define ADVANCE() \
    while (t.before < s->lines.length) \
    { \
        TRY(charge(s, 1)); \
        const litryn_native_scene_ref ref = lines[t.before].owner; \
        const litryn_text_display_view *display = &children[ref.story].display; \
        const litryn_publishing_frame *f = &model->frames[display->line_frames[ref.local]]; \
        if (f->page > page || (f->page == page && (!painted || f->paint > last))) \
        { \
            break; \
        } \
        ++t.before; \
    }
        for (; row < model->layer_count && model->layers[row].page == page; ++row)
        {
            const litryn_publishing_layer *layer = &model->layers[row];
            /* What closes belongs to the rows before, in their document layer. */
            while (open_count && layer->depth <= open[open_count - 1].depth)
            {
                ADVANCE();
                TRY(close_group(&t, &model->nodes[open[open_count - 1].node]));
                --open_count;
            }
            t.non_printing = layer->non_printing;
            switch (layer->kind)
            {
                case LITRYN_PUBLISHING_LAYER_GROUP:
                {
                    const litryn_publishing_node *node = &model->nodes[layer->node];
                    if (group_has_scope(node))
                    {
                        REQUIRE(open_count < LITRYN_PUBLISHING_GROUP_DEPTH);
                        ADVANCE();
                        TRY(open_group(&t, node, 0));
                        open[open_count].node = layer->node;
                        open[open_count++].depth = layer->depth;
                    }
                    break;
                }
                case LITRYN_PUBLISHING_LAYER_INSTANCE:
                {
                    const litryn_publishing_node *node = &model->nodes[layer->node];
                    const litryn_publishing_placement *placed = &model->placements[layer->object];
                    ADVANCE();
                    if (group_has_scope(node))
                    {
                        REQUIRE(open_count < LITRYN_PUBLISHING_GROUP_DEPTH);
                        TRY(open_group(&t, node, 0));
                        open[open_count].node = layer->node;
                        open[open_count++].depth = layer->depth;
                    }
                    TRY(paint_artwork_part(&t, placed->artwork, 1, placed, layer->part));
                    last = layer->paint;
                    painted = true;
                    break;
                }
                case LITRYN_PUBLISHING_LAYER_GRAPHIC:
                {
                    const litryn_publishing_graphic *g = &model->graphics[layer->object];
                    ADVANCE();
                    TRY(leaf_open(&t, &model->nodes[layer->node], 0));
                    TRY(paint_graphic(&t, g, layer->object));
                    TRY(leaf_close(&t, &model->nodes[layer->node]));
                    last = layer->paint;
                    painted = true;
                    break;
                }
                case LITRYN_PUBLISHING_LAYER_IMAGE:
                {
                    const litryn_publishing_image *g = &model->images[layer->object];
                    ADVANCE();
#if LITRYN_NATIVE_RASTER
                    TRY(leaf_open(&t, &model->nodes[layer->node], 0));
                    TRY(paint_image(&t, g, model->graphic_count + layer->object));
                    TRY(leaf_close(&t, &model->nodes[layer->node]));
#else
                    (void)g;
                    return LITRYN_ERROR_INVALID_ARGUMENT;
#endif
                    last = layer->paint;
                    painted = true;
                    break;
                }
                case LITRYN_PUBLISHING_LAYER_FRAME:
                {
                    /* Its lines are those between the scope's two records, after its own paint
                     * (LANGUAGE_12 §5): fill and stroke behind its text. */
                    const litryn_publishing_node *node = &model->nodes[layer->node];
                    const litryn_publishing_frame *frame = &model->frames[layer->object];
                    const bool scoped = group_has_scope(node);
                    if (scoped || frame->paint_box || frame->rule_box || t.boxes)
                    {
                        ADVANCE();
                    }
                    if (scoped)
                    {
                        TRY(open_group(&t, node, 0));
                    }
                    t.frame = layer->paint + 1;
                    TRY(paint_frame_box(&t, frame->paint_box, frame->lengths));
                    TRY(paint_frame_rules(&t, frame));
                    TRY(paint_paragraph_boxes(&t, page, layer->paint));
                    t.frame = 0;
                    last = layer->paint;
                    painted = true;
                    if (scoped)
                    {
                        ADVANCE();
                        TRY(close_group(&t, &model->nodes[layer->node]));
                    }
                    break;
                }
                case LITRYN_PUBLISHING_LAYER_REGION:
                {
                    /* A region paints exactly as a frame does, its own fields included. */
                    const bool scoped =
                        layer->node != SIZE_MAX && group_has_scope(&model->nodes[layer->node]);
                    const litryn_publishing_frame *region = &model->frames[layer->object];
                    if (scoped || t.boxes || region->rule_box)
                    {
                        ADVANCE();
                    }
                    if (scoped)
                    {
                        TRY(open_group(&t, &model->nodes[layer->node], 0));
                    }
                    t.frame = layer->paint + 1;
                    TRY(paint_frame_rules(&t, region));
                    TRY(paint_paragraph_boxes(&t, page, layer->paint));
                    t.frame = 0;
                    last = layer->paint;
                    painted = true;
                    if (scoped)
                    {
                        ADVANCE();
                        TRY(close_group(&t, &model->nodes[layer->node]));
                    }
                    break;
                }
                case LITRYN_PUBLISHING_LAYER_ITEM:
                {
                    /* The groups around it in its artwork wrap its text as they wrap the
                     * artwork's graphics, inside the use's own scope. */
                    size_t chain[LITRYN_PUBLISHING_GROUP_DEPTH];
                    size_t count = 0;
                    const size_t text = model->instances[layer->object].resolved.node;
                    for (size_t at = text < model->node_count ? model->nodes[text].parent
                                                              : SIZE_MAX;
                         at != SIZE_MAX; at = model->nodes[at].parent)
                    {
                        if (group_has_scope(&model->nodes[at]))
                        {
                            REQUIRE(count < LITRYN_PUBLISHING_GROUP_DEPTH);
                            chain[count++] = at;
                        }
                    }
                    if (count || t.boxes)
                    {
                        ADVANCE();
                    }
                    for (size_t k = count; k--;)
                    {
                        TRY(open_group(&t, &model->nodes[chain[k]], 0));
                    }
                    t.frame = layer->paint + 1;
                    TRY(paint_paragraph_boxes(&t, page, layer->paint));
                    t.frame = 0;
                    last = layer->paint;
                    painted = true;
                    if (count)
                    {
                        ADVANCE();
                        for (size_t k = 0; k < count; ++k)
                        {
                            TRY(close_group(&t, &model->nodes[chain[k]]));
                        }
                    }
                    break;
                }
            }
        }
        while (open_count)
        {
            ADVANCE();
            TRY(close_group(&t, &model->nodes[open[open_count - 1].node]));
            --open_count;
        }
#undef ADVANCE
        /* Every line of this page precedes the next page's records. */
        while (t.before < s->lines.length)
        {
            const litryn_native_scene_ref ref = lines[t.before].owner;
            const litryn_text_display_view *display = &children[ref.story].display;
            if (model->frames[display->line_frames[ref.local]].page > page)
            {
                break;
            }
            ++t.before;
        }
    }
    return collect_figures(&t);
}

/* Scene line i (story line `local` of c) takes c's inspection regions on that line, renumbered. */
static litryn_result take_regions(litryn_native_scene *s, child *c, size_t i, size_t local,
                                  size_t cluster, litryn_vector *regions,
                                  litryn_vector *contributors)
{
    const litryn_glyph_geometry_line *line = &c->display.lines[local];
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
            REQUIRE(r.cluster >= line->first_cluster &&
                    r.cluster - line->first_cluster < line->cluster_count);
            r.cluster = cluster + r.cluster - line->first_cluster;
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
    const litryn_glyph_geometry_line *line = &c->display.lines[local];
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
            REQUIRE(cell.cluster >= line->first_cluster &&
                    cell.cluster - line->first_cluster < line->cluster_count);
            cell.cluster = cluster + cell.cluster - line->first_cluster;
        }
        TRY(litryn_vector_append(cells, &cell, 1));
        TRY(litryn_vector_append(&s->cells, &ref, 1));
    }
    return LITRYN_OK;
}

/* The editing index's page chunks, when its orders are implicit (LIVE_PUBLISHING, native records
 * by page): a page whose lines are one story's consecutive lines takes that story's own chunk for
 * the page, placed with the story's bases (assemble_pages checks its boxes again); any other page's
 * cells are read and renumbered into a new chunk. The inspection's regions are placed or read the
 * same way (its assembly validates every region again). */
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
        const size_t page = c0->display.lines[lines[i].owner.local].page;
        size_t end = i + 1;
        /* Releasing a story's queries keeps its chunks, page boxes and line boxes. */
        bool run = true;
        for (; end < line_count; ++end)
        {
            const child *c = &children[lines[end].owner.story];
            const size_t local = lines[end].owner.local;
            if (c->display.lines[local].page != page)
            {
                break;
            }
            const litryn_glyph_geometry_line *before = &c->display.lines[local - (local > 0)];
            run = run && lines[end].owner.story == story && local &&
                  local == lines[end - 1].owner.local + 1 &&
                  c->display.lines[local].first_cluster ==
                      before->first_cluster + before->cluster_count;
        }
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
            const litryn_glyph_geometry_line *line = &c->display.lines[local];
            litryn_line_box box = c->display.line_boxes[local];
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
            cluster += line->cluster_count;
        }
        /* The story's segments for this page, each placed: one, or several where lines moved
         * onto it. */
        while (regions_found)
        {
            const litryn_glyph_geometry_line *top =
                &c0->display.lines[lines[first_line].owner.local];
            litryn_inspection_segment placed = regions_of;
            /* Unsigned arithmetic: each placed base is a number the scene's regions hold. */
            placed.line = regions_of.line - lines[first_line].owner.local + first_line;
            placed.cluster = regions_of.cluster - top->first_cluster + first_cluster;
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
        if (single && found)
        {
            const litryn_native_edit_chunk_extent e = litryn_native_edit_chunk_extent_get(g.chunk);
            const litryn_glyph_geometry_line *top =
                &c0->display.lines[lines[first_line].owner.local];
            litryn_native_edit_segment placed = g;
            placed.line = g.line - lines[first_line].owner.local + first_line;
            placed.cluster = e.has_clusters ? g.cluster - top->first_cluster + first_cluster : 0;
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
        }
        else if (cells->length > first_cell)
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
        TRY(litryn_native_edit_assemble_pages(s->allocator, edit, parts->segments.data,
                                              parts->sources.data, parts->from.data,
                                              parts->segments.length, limit, &s->interaction));
    }
    else
    {
        TRY(litryn_native_edit_create(s->allocator, edit, limit, &s->interaction));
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
        TRY(child_check(source, authored, publishing, &model, i, publication, owners[i],
                        retained && retained[i], &c));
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
    TRY(litryn_vector_reserve(&s->lines, line_count));
    TRY(litryn_vector_reserve(&s->cells, cell_count));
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
            if (model.pages[p].bleed[k].absolute.numerator)
            {
                s->bleed_status =
                    litryn_layout_from_length(model.pages[p].bleed[k], &units.bleed[k]);
            }
            if (model.pages[p].slug[k].absolute.numerator && s->bleed_status == LITRYN_OK)
            {
                s->bleed_status = litryn_layout_from_length(model.pages[p].slug[k], &slug);
            }
            units.media[k] = slug > units.bleed[k] ? slug : units.bleed[k];
        }
        TRY(litryn_vector_append(&s->bleed, &units, 1));
        if (model.pages[p].in_spread)
        {
            spread_pages = true;
        }
        box.consumed_flow_extent = box.body_bottom - box.body_top;
        box.blank = true;
        TRY(litryn_vector_append(pages, &box, 1));
    }
    litryn_vector_clear(&s->spreads);
    if (spread_pages)
    {
        TRY(spread_places(s, &model));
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
            TRY(litryn_vector_append(components, &entry, 1));
        }
        size_t boxed = SIZE_MAX;
        litryn_layout_unit box[4] = {0};
        for (size_t k = 0; k < c->display.line_count; ++k)
        {
            TRY(charge(s, 1));
            const size_t frame = c->display.line_frames[k];
            REQUIRE(frame < model.frame_count && model.frames[frame].story == i &&
                    model.frames[frame].page == c->display.lines[k].page &&
                    litryn_line_box_equal(c->inspection.line_boxes[k], c->edit.line_boxes[k]) &&
                    litryn_line_box_equal(c->inspection.line_boxes[k], c->display.line_boxes[k]));
            if (frame != boxed)
            {
                TRY(frame_gradient_box(&model.frames[frame], box));
                boxed = frame;
            }
            litryn_native_scene_line entry = {.owner = {i, k},
                                              .paint = model.frames[frame].paint,
                                              .non_printing = model.frames[frame].non_printing};
            memcpy(entry.box, box, sizeof(box));
            TRY(litryn_vector_append(&s->lines, &entry, 1));
        }
    }
    for (size_t i = line_count / 2; i; --i)
    {
        TRY(sift(s, &model, i - 1, line_count));
    }
    litryn_native_scene_line *lines = s->lines.data;
    for (size_t i = line_count; i > 1; --i)
    {
        const litryn_native_scene_line swap = lines[0];
        lines[0] = lines[i - 1];
        lines[i - 1] = swap;
        TRY(sift(s, &model, 0, i - 1));
    }
    /* One fresh story whose lines keep their own order, under the same identity and pages: every
     * base is zero and every renumbering the identity, so the descriptors built below would equal
     * the story's own, entry for entry. Its inspection and editing index then serve the scene as
     * they are; building equal copies doubled both. */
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
        const litryn_glyph_geometry_line *line = &children[0].display.lines[i];
        borrow = lines[i].owner.local == i && line->first_cluster == first;
        first += line->cluster_count;
    }
    for (size_t i = 0, first = 0; borrow && i < line_count; ++i)
    {
        TRY(charge(s, 1));
        lines[i].first_cluster = first;
        first += children[0].display.lines[i].cluster_count;
    }
    for (size_t k = 0; borrow && k < cell_count; ++k)
    {
        const litryn_native_scene_ref ref = {0, k};
        TRY(litryn_vector_append(&s->cells, &ref, 1));
    }
    if (borrow)
    {
        s->inspection = children[0].owner->inspection;
        s->interaction = children[0].owner->interaction.geometry;
        s->borrowed = true;
        return collect_graphics(s, &model, resources, resource_count);
    }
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
        litryn_line_box box = c->display.line_boxes[local];
        box.order += c->reading;
        TRY(litryn_vector_append(boxes, &box, 1));
        lines[i].first_cluster = cluster;
        TRY(take_regions(s, c, i, local, cluster, regions, contributors));
        TRY(take_cells(s, c, lines[i].owner.story, i, local, cluster, cells));
        cluster += c->display.lines[local].cluster_count;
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
                                                      .line_boxes = boxes->data};
    litryn_native_edit_bend *bends = NULL;
    if (!paged)
    {
        const litryn_result b = scene_bends(s, 0, cell_count, &bends);
        if (b != LITRYN_OK)
        {
            page_parts_destroy(&parts);
            return b;
        }
    }
    const litryn_native_edit_descriptors edit = {.identity = s->identity,
                                                 .targets = target_count,
                                                 .pages = page_count,
                                                 .lines = line_count,
                                                 .clusters = cluster_count,
                                                 .cells = paged ? NULL : cells->data,
                                                 .count = cell_count,
                                                 .page_boxes = pages->data,
                                                 .framed = true,
                                                 .line_boxes = boxes->data,
                                                 .bends = bends};
    const litryn_result r = indexes(s, &inspection, &edit, paged ? &parts : NULL);
    if (bends)
    {
        litryn_deallocate(s->allocator, bends, cell_count * sizeof(*bends),
                          _Alignof(litryn_native_edit_bend));
    }
    page_parts_destroy(&parts);
    TRY(r);
    TRY(charge(s, litryn_native_edit_construction(s->interaction)));
    return collect_graphics(s, &model, resources, resource_count);
}

bool litryn_native_scene_borrowed(const litryn_native_scene *s)
{
    return s && s->borrowed;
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
    litryn_path_segment *const *blocks = s->windows.data;
    for (size_t i = 0; i < s->windows.length; ++i)
    {
        litryn_deallocate(s->allocator, blocks[i], WINDOW_BLOCK * 5 * sizeof(litryn_path_segment),
                          _Alignof(litryn_path_segment));
    }
    litryn_vector_destroy(&s->windows);
    litryn_vector *outlines = s->outlines.data;
    for (size_t i = 0; i < s->outlines.length; ++i)
    {
        litryn_vector_destroy(&outlines[i]);
    }
    litryn_vector_destroy(&s->outlines);
    effect_block *const *effects = s->effects.data;
    for (size_t i = 0; i < s->effects.length; ++i)
    {
        block_release(effects[i]);
    }
    litryn_vector_destroy(&s->effects);
    litryn_vector_destroy(&s->bleed);
    litryn_vector_destroy(&s->spreads);
    litryn_vector_destroy(&s->document_identity);
    litryn_vector_destroy(&s->page_labels);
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

litryn_result litryn_native_scene_create(litryn_allocator allocator, const litryn_source *source,
                                         const litryn_authored_result *authored,
                                         const litryn_publishing *publishing,
                                         litryn_u64 publication,
                                         const litryn_native_presentation *const *children,
                                         size_t count, litryn_raster_image *const *resources,
                                         size_t resource_count, litryn_native_scene_limits limits,
                                         litryn_native_scene **out)
{
    return litryn_native_scene_create_retained(allocator, source, authored, publishing, publication,
                                               children, NULL, count, resources, resource_count,
                                               limits, NULL, out);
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
                               .refusal = effects ? effects->refusal : NULL};
    cache_begin(s->effect_cache);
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
    INIT(&s->bleed, litryn_text_svg_page_extent);
    INIT(&s->spreads, litryn_text_svg_spread_page);
    INIT(&s->document_identity, unsigned char);
    INIT(&s->page_labels, litryn_text_svg_page_label);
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
        for (size_t i = 0; result == LITRYN_OK && i < 4; ++i)
        {
            s->identity_at[i] = s->document_identity.length;
            s->identity_length[i] = graph.identity_length[i];
            result = graph.identity_length[i]
                         ? litryn_vector_append(&s->document_identity, graph.identity[i],
                                                graph.identity_length[i])
                         : LITRYN_OK;
        }
        /* Each page's label, by its numbering's PDF style. */
        static const char styles[] = {'D', 'D', 'r', 'R', 'a', 'A', 'P', 0};
        for (size_t i = 0; result == LITRYN_OK && i < graph.page_count; ++i)
        {
            const litryn_publishing_page *page = graph.pages + i;
            litryn_text_svg_page_label label = {
                .style = page->label_style < sizeof(styles) ? styles[page->label_style] : 'D',
                .prefix_length = page->label_prefix,
                .number = page->number};
            memcpy(label.label, page->label, sizeof(label.label));
            result = litryn_vector_append(&s->page_labels, &label, 1);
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
    cache_sweep(s->effect_cache);
    s->effect_cache = NULL; /* Borrowed for the build only. */
    s->refusal = NULL;
    *out = s;
    return LITRYN_OK;
}

litryn_result litryn_native_scene_get(const litryn_native_scene *s, litryn_native_scene_view *out)
{
    REQUIRE(s && out);
    *out = (litryn_native_scene_view){s->identity,   s->inspection,   s->interaction,
                                      s->lines.data, s->lines.length, s->children.length,
                                      s->visits,     s->live,         s->peak};
    return LITRYN_OK;
}

litryn_result litryn_native_scene_replace_child(litryn_native_scene *s, const litryn_source *source,
                                                const litryn_authored_result *authored,
                                                const litryn_publishing *publishing, size_t story,
                                                const litryn_native_presentation *p)
{
    REQUIRE(s && p && story < s->children.length);
    litryn_publishing_view model;
    TRY(litryn_publishing_get(publishing, &model));
    child *children = s->children.data;
    child fresh;
    TRY(child_check(source, authored, publishing, &model, story, s->identity.frame, p, false,
                    &fresh));
    const child *old = &children[story];
    /* The scene's stops, cells and paint were built from the retained geometry. */
    if (fresh.display.draw_count != old->display.draw_count ||
        fresh.display.rule_count != old->display.rule_count ||
        fresh.display.line_count != old->display.line_count ||
        fresh.display.cluster_count != old->display.cluster_count ||
        fresh.display.display_length != old->display.display_length ||
        fresh.edit.count != old->edit.count || fresh.edit.targets != old->edit.targets ||
        !draws_same(&fresh.display, &old->display) ||
        (fresh.display.line_count &&
         memcmp(fresh.display.lines, old->display.lines,
                fresh.display.line_count * sizeof(*fresh.display.lines))) ||
        (fresh.display.display_length &&
         memcmp(fresh.display.display, old->display.display, fresh.display.display_length)))
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    /* Keep the scene's own running fields of this child; only its source of truth changes. */
    fresh.reading = old->reading;
    fresh.groups = old->groups;
    fresh.targets = old->targets;
    fresh.components = old->components;
    fresh.region = old->region;
    fresh.cell = old->cell;
    children[story] = fresh;
    return LITRYN_OK;
}

litryn_result litryn_native_scene_child(const litryn_native_scene *s, size_t story,
                                        const litryn_native_presentation **out)
{
    REQUIRE(s && out && story < s->children.length);
    *out = ((const child *)s->children.data)[story].owner;
    return LITRYN_OK;
}

litryn_result litryn_native_scene_stop(const litryn_native_scene *s, litryn_inspection_identity id,
                                       size_t global, litryn_native_scene_ref *out)
{
    REQUIRE(s && out && identity(id, s->identity) && global / 2 < s->cells.length);
    litryn_native_edit_stop checked;
    TRY(litryn_native_edit_stop_get(s->interaction, id, global, &checked));
    litryn_native_scene_ref ref = ((const litryn_native_scene_ref *)s->cells.data)[global / 2];
    const child *c = &((const child *)s->children.data)[ref.story];
    ref.local = 2 * ref.local + global % 2;
    TRY(litryn_native_edit_stop_get(c->owner->interaction.geometry, c->edit.identity, ref.local,
                                    &checked));
    *out = ref;
    return LITRYN_OK;
}

litryn_result litryn_native_scene_locate_stop(const litryn_native_scene *s,
                                              litryn_inspection_identity id,
                                              litryn_native_scene_ref ref, size_t *out)
{
    REQUIRE(s && out && identity(id, s->identity) && ref.story < s->children.length);
    const child *c = &((const child *)s->children.data)[ref.story];
    litryn_native_edit_stop checked;
    TRY(litryn_native_edit_stop_get(c->owner->interaction.geometry, c->edit.identity, ref.local,
                                    &checked));
    const litryn_native_scene_ref *cells = s->cells.data;
    for (size_t i = 0; i < s->cells.length; ++i)
    {
        if (cells[i].story == ref.story && cells[i].local == ref.local / 2)
        {
            const size_t global = i * 2 + ref.local % 2;
            TRY(litryn_native_edit_stop_get(s->interaction, id, global, &checked));
            *out = global;
            return LITRYN_OK;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result lookup(const litryn_native_scene *s, litryn_inspection_identity id,
                            size_t global, bool component, litryn_native_scene_ref *out)
{
    REQUIRE(s && out && identity(id, s->identity));
    const child *children = s->children.data;
    for (size_t i = 0; i < s->children.length; ++i)
    {
        const child *c = &children[i];
        const size_t base = component ? c->components : c->targets;
        const size_t count = component ? c->inspection.component_count : c->edit.targets;
        if (global >= base && global - base < count)
        {
            *out = (litryn_native_scene_ref){i, global - base};
            return LITRYN_OK;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_native_scene_target(const litryn_native_scene *s,
                                         litryn_inspection_identity id, size_t global,
                                         litryn_native_scene_ref *out)
{
    return lookup(s, id, global, false, out);
}

litryn_result litryn_native_scene_component(const litryn_native_scene *s,
                                            litryn_inspection_identity id, size_t global,
                                            litryn_native_scene_ref *out)
{
    return lookup(s, id, global, true, out);
}

/* Rows a table repeats after a break (LANGUAGE_12 §8, litryn_native_table_repeat), placed among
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
    REQUIRE(local_total == total_lines);
    size_t *global = NULL, *line_map = NULL, *graphic_map = NULL;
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
    litryn_result status = total_lines ? litryn_allocate(a, total_lines * sizeof(size_t),
                                                         _Alignof(size_t), (void **)&global)
                                       : LITRYN_OK;
    if (status == LITRYN_OK && total_lines)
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
    size_t e = 0, j = 0, placed = 0;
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
            tags[i].line = tags[i].boxed ? line_map[tags[i].line] : tags[i].line;
        }
        for (size_t i = 0; i < destination_count; ++i)
        {
            destinations[i].line = line_map[destinations[i].line];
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

/* PDF output reads each PNG's pixels (its samples and soft mask), which no owner keeps (I2): the
 * graphics copied, each PNG record pointing at its file's pixels, decoded for the output and
 * released after it (pixels_release). An effect's own raster already has its pixels. */
typedef struct pixel_graphics
{
    litryn_text_svg_graphic *graphics;
    void **held; /* The owner each record acquired from, or NULL. */
    size_t count;
} pixel_graphics;

static void pixels_release(litryn_allocator a, pixel_graphics *p)
{
    for (size_t i = 0; p->held && i < p->count; ++i)
    {
#if LITRYN_NATIVE_RASTER
        litryn_raster_image_pixels_release(p->held[i], false);
#endif
    }
    if (p->graphics)
    {
        litryn_deallocate(a, p->graphics, p->count * sizeof(*p->graphics),
                          _Alignof(litryn_text_svg_graphic));
        litryn_deallocate(a, p->held, p->count * sizeof(*p->held), _Alignof(void *));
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
                  !graphics[i].image.rgba && !litryn_text_svg_image_direct(&graphics[i].image);
    }
    if (!needed)
    {
        return LITRYN_OK;
    }
#if LITRYN_NATIVE_RASTER
    if (count > *storage / (sizeof(*out->graphics) + sizeof(*out->held)))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *storage -= count * (sizeof(*out->graphics) + sizeof(*out->held));
    TRY(litryn_allocate(a, count * sizeof(*out->graphics), _Alignof(litryn_text_svg_graphic),
                        (void **)&out->graphics));
    if (litryn_allocate(a, count * sizeof(*out->held), _Alignof(void *), (void **)&out->held) !=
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
    litryn_raster_image *const *images = s->images.data;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_text_svg_image *im = &out->graphics[i].image;
        if (!im->encoded || im->format != LITRYN_TEXT_SVG_PNG || im->rgba ||
            litryn_text_svg_image_direct(im))
        {
            continue;
        }
        litryn_raster_image *owner = NULL;
        for (size_t k = 0; k < s->images.length && !owner; ++k)
        {
            owner = !memcmp(litryn_raster_image_view(images[k]).digest, im->digest, 32) ? images[k]
                                                                                        : NULL;
        }
        const unsigned char *rgba = NULL;
        const litryn_result r =
            owner ? litryn_raster_image_pixels(owner, &rgba) : LITRYN_ERROR_INVALID_ARGUMENT;
        if (r != LITRYN_OK)
        {
            pixels_release(a, out);
            return r;
        }
        out->held[i] = owner;
        im->rgba = rgba;
    }
    return LITRYN_OK;
#else
    (void)s, (void)a, (void)storage;
    return LITRYN_ERROR_INVALID_ARGUMENT;
#endif
}

static litryn_result scene_paint(const litryn_native_scene *s, litryn_allocator allocator,
                                 litryn_text_svg_limits limits, litryn_vector *out,
                                 litryn_text_svg_work *work, bool pdf, size_t page,
                                 litryn_text_svg_paging *paging, const int64_t *pdfx_time)
{
    REQUIRE(s && out && work && litryn_allocator_is_valid(allocator));
    if ((pdf || page != SIZE_MAX) && s->bleed_status != LITRYN_OK)
    {
        return s->bleed_status;
    }
    const litryn_text_svg_page_extent *bleed = s->bleed.data;
    /* The editor's fragment previews the paper's colour; output, PDF or standalone SVG, does not
     * paint the paper (LANGUAGE_12 §5). */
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
    /* A PDF also says how the lines read and where its links go: reading order, the global line
     * of each child's local line, then the link and destination records. */
    const size_t logical_count = pdf ? count : 0;
    const child *held = s->children.data;
    size_t link_count = 0;
    size_t formula_count = 0;
    size_t span_count = 0;
    size_t label_count = 0;
    size_t tag_count = 0;
    for (size_t i = 0; pdf && i < s->children.length; ++i)
    {
        link_count += held[i].owner->links.length;
        formula_count += held[i].owner->formulas.length;
        span_count += s->furniture[i] ? 0 : held[i].owner->spans.length;
        label_count += held[i].owner->labels.length;
        tag_count += s->furniture[i] ? 0 : held[i].owner->tags.length;
    }
    const size_t scratch_limit = limits.storage_bytes - order_bytes;
    if (logical_count > scratch_limit / (2 * sizeof(size_t)) ||
        link_count >
            (scratch_limit - logical_count * 2 * sizeof(size_t)) / sizeof(litryn_text_svg_link) ||
        label_count > (scratch_limit - logical_count * 2 * sizeof(size_t) -
                       link_count * sizeof(litryn_text_svg_link)) /
                          sizeof(litryn_text_svg_destination) ||
        tag_count > (scratch_limit - logical_count * 2 * sizeof(size_t) -
                     link_count * sizeof(litryn_text_svg_link) -
                     label_count * sizeof(litryn_text_svg_destination)) /
                        (sizeof(litryn_text_svg_tag) + sizeof(size_t)) ||
        logical_count > (scratch_limit - logical_count * 2 * sizeof(size_t) -
                         link_count * sizeof(litryn_text_svg_link) -
                         label_count * sizeof(litryn_text_svg_destination) -
                         tag_count * sizeof(litryn_text_svg_tag)) /
                            sizeof(size_t))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t logical_bytes = logical_count * 2 * sizeof(size_t);
    /* Tables the loops below fill hold at least one entry, so they exist whenever the loops run. */
    const size_t link_bytes = (link_count ? link_count : 1) * sizeof(litryn_text_svg_link);
    const size_t destination_bytes =
        (label_count ? label_count : 1) * sizeof(litryn_text_svg_destination);
    const size_t tag_bytes = tag_count * sizeof(litryn_text_svg_tag);
    const size_t line_tag_bytes = logical_count * sizeof(size_t);
    if (formula_count > (scratch_limit - logical_bytes - link_bytes - destination_bytes -
                         tag_bytes - line_tag_bytes) /
                            sizeof(litryn_text_svg_formula))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t formula_bytes = formula_count * sizeof(litryn_text_svg_formula);
    if (span_count > (scratch_limit - logical_bytes - link_bytes - destination_bytes - tag_bytes -
                      line_tag_bytes - formula_bytes) /
                         sizeof(litryn_text_svg_span))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t span_bytes = span_count * sizeof(litryn_text_svg_span);
    /* Each child's display, first global line and first tag: sized to the children (D11). */
    const size_t story_count = s->children.length;
    if (story_count > (scratch_limit - logical_bytes - link_bytes - destination_bytes - tag_bytes -
                       line_tag_bytes - formula_bytes - span_bytes) /
                          (sizeof(const litryn_text_display *) + 2 * sizeof(size_t)))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t story_bytes = (story_count ? story_count : 1) *
                               (sizeof(const litryn_text_display *) + 2 * sizeof(size_t));
    const size_t bytes = order_bytes + logical_bytes + link_bytes + destination_bytes + tag_bytes +
                         line_tag_bytes + formula_bytes + span_bytes + story_bytes;
    litryn_text_svg_line *order = NULL;
    size_t *logical = NULL;
    litryn_text_svg_link *links = NULL;
    litryn_text_svg_destination *destinations = NULL;
    litryn_text_svg_tag *tags = NULL;
    size_t *line_tags = NULL;
    litryn_text_svg_formula *formulas = NULL;
    litryn_text_svg_span *spans = NULL;
    void *per_story = NULL;
    litryn_result status = LITRYN_OK;
    if (count)
    {
        status = litryn_allocate(allocator, order_bytes, _Alignof(litryn_text_svg_line),
                                 (void **)&order);
    }
    if (status == LITRYN_OK && logical_bytes)
    {
        status = litryn_allocate(allocator, logical_bytes, _Alignof(size_t), (void **)&logical);
    }
    if (status == LITRYN_OK && link_bytes)
    {
        status =
            litryn_allocate(allocator, link_bytes, _Alignof(litryn_text_svg_link), (void **)&links);
    }
    if (status == LITRYN_OK && destination_bytes)
    {
        status = litryn_allocate(allocator, destination_bytes,
                                 _Alignof(litryn_text_svg_destination), (void **)&destinations);
    }
    if (status == LITRYN_OK && tag_bytes)
    {
        status =
            litryn_allocate(allocator, tag_bytes, _Alignof(litryn_text_svg_tag), (void **)&tags);
    }
    if (status == LITRYN_OK && line_tag_bytes)
    {
        status = litryn_allocate(allocator, line_tag_bytes, _Alignof(size_t), (void **)&line_tags);
    }
    if (status == LITRYN_OK && formula_bytes)
    {
        status = litryn_allocate(allocator, formula_bytes, _Alignof(litryn_text_svg_formula),
                                 (void **)&formulas);
    }
    if (status == LITRYN_OK && span_bytes)
    {
        status =
            litryn_allocate(allocator, span_bytes, _Alignof(litryn_text_svg_span), (void **)&spans);
    }
    if (status == LITRYN_OK && story_bytes)
    {
        status = litryn_allocate(allocator, story_bytes, _Alignof(size_t), &per_story);
        if (status == LITRYN_OK)
        {
            memset(per_story, 0, story_bytes);
        }
    }
    /* Each Formula's MathML, its associated file (built below, for a PDF only). */
    litryn_vector mathml = {0};
    const litryn_result mathml_made = litryn_vector_init(&mathml, allocator, 1, 1);
    status = status == LITRYN_OK ? mathml_made : status;
#define SCENE_RELEASE() \
    do \
    { \
        litryn_vector_destroy(&mathml); \
        litryn_deallocate(allocator, per_story, story_bytes, _Alignof(size_t)); \
        litryn_deallocate(allocator, spans, span_bytes, _Alignof(litryn_text_svg_span)); \
        litryn_deallocate(allocator, formulas, formula_bytes, _Alignof(litryn_text_svg_formula)); \
        litryn_deallocate(allocator, line_tags, line_tag_bytes, _Alignof(size_t)); \
        litryn_deallocate(allocator, tags, tag_bytes, _Alignof(litryn_text_svg_tag)); \
        litryn_deallocate(allocator, destinations, destination_bytes, \
                          _Alignof(litryn_text_svg_destination)); \
        litryn_deallocate(allocator, links, link_bytes, _Alignof(litryn_text_svg_link)); \
        litryn_deallocate(allocator, logical, logical_bytes, _Alignof(size_t)); \
        litryn_deallocate(allocator, order, order_bytes, _Alignof(litryn_text_svg_line)); \
    } while (0)
    if (status == LITRYN_OK && (!per_story || !links || !destinations))
    {
        status = LITRYN_ERROR_OUT_OF_MEMORY; /* Each holds at least one entry when allocated. */
    }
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
    size_t *tag_base = first + story_count;
    const litryn_text_display **parts =
        (const litryn_text_display **)(void *)(tag_base + story_count);
    const child *children = s->children.data;
    size_t local_lines = 0;
    for (size_t i = 0; i < s->children.length; ++i)
    {
        parts[i] = litryn_render_frame_display(children[i].owner->frame);
        first[i] = local_lines;
        local_lines += children[i].display.line_count;
    }
    if (logical)
    {
        /* Which global line each child's local line became, then the children's source lines in
         * reading order. Generated continuation changes neither: it is the same story. */
        size_t *global = logical + count;
        for (size_t i = 0; i < count; ++i)
        {
            global[first[lines[i].owner.story] + lines[i].owner.local] = i;
        }
        size_t at = 0;
        for (size_t r = 0; r < s->children.length; ++r)
        {
            const size_t story = s->reading[r];
            const litryn_text_display_view *display = &children[story].display;
            for (size_t k = 0; k < display->line_count; ++k)
            {
                logical[at++] = global[first[story] + display->source_lines[k]];
            }
        }
    }
    /* Labels are document-wide, and furniture repeats them: the first placed in reading order is
     * where they lead. A link whose target has no place, an overset one, stays plain text. */
    size_t destination_count = 0;
    for (size_t r = 0; logical && r < s->children.length; ++r)
    {
        const size_t story = s->reading[r];
        const litryn_native_label *labels = children[story].owner->labels.data;
        for (size_t k = 0; k < children[story].owner->labels.length; ++k)
        {
            /* Output has no place on a non-printing layer to lead to. */
            const size_t at_line = logical[count + first[story] + labels[k].line];
            bool known = lines[at_line].non_printing;
            for (size_t i = 0; i < destination_count && !known; ++i)
            {
                known = !strcmp(destinations[i].name, labels[k].label);
            }
            if (!known)
            {
                destinations[destination_count++] =
                    (litryn_text_svg_destination){labels[k].label, at_line};
            }
        }
    }
    /* Each story's elements in reading order, furniture having none. */
    size_t tags_used = 0;
    const unsigned char *language = NULL;
    size_t language_length = 0;
    for (size_t r = 0; logical && r < s->children.length; ++r)
    {
        const size_t story = s->reading[r];
        const litryn_native_presentation *owner = children[story].owner;
        if (s->furniture[story])
        {
            continue;
        }
        const unsigned char *text = owner->semantic_bytes.data;
        if (!language && owner->language_length)
        {
            language = text + owner->language;
            language_length = owner->language_length;
        }
        tag_base[story] = tags_used;
        const litryn_native_tag *from = owner->tags.data;
        for (size_t k = 0; k < owner->tags.length; ++k)
        {
            /* A Span's language is its paragraph's other one, whatever the document's. */
            const bool own_language = from[k].language_length &&
                                      (from[k].role == LITRYN_TEXT_SVG_ROLE_SPAN ||
                                       from[k].language_length != language_length ||
                                       memcmp(text + from[k].language, language, language_length));
            litryn_text_svg_tag tag = {
                .role = (litryn_text_svg_role)from[k].role,
                .level = from[k].level,
                .parent = from[k].parent == SIZE_MAX ? SIZE_MAX : from[k].parent + tag_base[story],
                .key = from[k].key,
                .alt = from[k].has_alt ? text + from[k].alt : NULL,
                .alt_length = from[k].alt_length,
                .language = own_language ? text + from[k].language : NULL,
                .language_length = own_language ? from[k].language_length : 0,
                .boxed = from[k].boxed,
                .line = from[k].boxed ? logical[count + first[story] + from[k].line] : 0,
                .row_span = from[k].row_span,
                .column_span = from[k].column_span,
                .continues = from[k].continues,
                .title = from[k].title_length ? text + from[k].title : NULL,
                .title_length = from[k].title_length};
            memcpy(tag.box, from[k].box, sizeof(tag.box));
            tags[tags_used++] = tag;
        }
    }
    for (size_t i = 0; logical && i < count; ++i)
    {
        const size_t story = lines[i].owner.story;
        const litryn_vector *local = &children[story].owner->line_tags;
        const size_t tag = s->furniture[story] || lines[i].owner.local >= local->length
                               ? SIZE_MAX
                               : ((const size_t *)local->data)[lines[i].owner.local];
        line_tags[i] = tag == SIZE_MAX ? SIZE_MAX : tag + tag_base[story];
    }
    size_t kept_links = 0;
    for (size_t i = 0; logical && i < s->children.length; ++i)
    {
        const litryn_native_presentation *owner = children[i].owner;
        const litryn_native_link *from = owner->links.data;
        for (size_t k = 0; k < owner->links.length; ++k)
        {
            const char *destination = NULL;
            for (size_t d = 0; d < destination_count && from[k].label[0] && !destination; ++d)
            {
                destination =
                    !strcmp(destinations[d].name, from[k].label) ? destinations[d].name : NULL;
            }
            if (destination || from[k].uri_length)
            {
                links[kept_links++] = (litryn_text_svg_link){
                    i,
                    from[k].logical_start,
                    from[k].logical_length,
                    s->furniture[i] || from[k].tag == SIZE_MAX ? SIZE_MAX
                                                               : from[k].tag + tag_base[i],
                    (const unsigned char *)owner->semantic_bytes.data + from[k].uri,
                    from[k].uri_length,
                    destination};
            }
        }
    }
    /* Furniture's maths reads as its notation too, in no element. */
    size_t kept_formulas = 0;
    for (size_t i = 0; logical && i < s->children.length; ++i)
    {
        const litryn_native_presentation *owner = children[i].owner;
        const litryn_native_formula *from = owner->formulas.data;
        for (size_t k = 0; k < owner->formulas.length; ++k)
        {
            formulas[kept_formulas++] = (litryn_text_svg_formula){
                i,
                from[k].logical_start,
                from[k].logical_length,
                s->furniture[i] ? SIZE_MAX : from[k].tag + tag_base[i],
                (const unsigned char *)owner->semantic_bytes.data + from[k].text,
                from[k].text_length};
        }
    }
    /* Each Formula's MathML (LANGUAGE_12 §12), from its TeX: parsed again here, where only a PDF
     * is written, never while a page is set. Furniture's maths is in no element. */
    for (size_t i = 0; logical && i < s->children.length && status == LITRYN_OK; ++i)
    {
        const litryn_native_presentation *owner = children[i].owner;
        const litryn_native_formula *from = owner->formulas.data;
        for (size_t k = 0; !s->furniture[i] && k < owner->formulas.length; ++k)
        {
            const unsigned char *notation =
                (const unsigned char *)owner->semantic_bytes.data + from[k].text;
            litryn_math_tree tree = {0};
            litryn_math_parse_report report;
            status = litryn_math_parse(allocator, notation, from[k].text_length, from[k].display,
                                       &tree, &report);
            const size_t at = mathml.length;
            if (status == LITRYN_OK && report.problem == LITRYN_MATH_PARSED)
            {
                status = litryn_math_mathml(&tree, notation, from[k].text_length, from[k].display,
                                            &mathml);
            }
            litryn_math_tree_destroy(&tree);
            if (status != LITRYN_OK)
            {
                break;
            }
            tags[from[k].tag + tag_base[i]].mathml_length = mathml.length - at;
        }
    }
    if (status == LITRYN_OK && mathml.capacity > limits.storage_bytes - bytes)
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status != LITRYN_OK)
    {
        SCENE_RELEASE();
        return status;
    }
    size_t mathml_at = 0;
    for (size_t i = 0; logical && i < s->children.length; ++i)
    {
        const litryn_native_formula *from = children[i].owner->formulas.data;
        for (size_t k = 0; !s->furniture[i] && k < children[i].owner->formulas.length; ++k)
        {
            litryn_text_svg_tag *tag = &tags[from[k].tag + tag_base[i]];
            tag->mathml =
                tag->mathml_length ? (const unsigned char *)mathml.data + mathml_at : NULL;
            mathml_at += tag->mathml_length;
        }
    }
    size_t kept_spans = 0;
    for (size_t i = 0; logical && i < s->children.length; ++i)
    {
        const litryn_native_span *from = children[i].owner->spans.data;
        for (size_t k = 0; !s->furniture[i] && k < children[i].owner->spans.length; ++k)
        {
            spans[kept_spans++] = (litryn_text_svg_span){
                i, from[k].logical_start, from[k].logical_length, from[k].tag + tag_base[i]};
        }
    }
    litryn_text_svg_structure structure = {.logical = logical,
                                           .links = links,
                                           .link_count = kept_links,
                                           .formulas = formulas,
                                           .formula_count = kept_formulas,
                                           .spans = spans,
                                           .span_count = kept_spans,
                                           .destinations = destinations,
                                           .destination_count = destination_count,
                                           .tags = tags,
                                           .tag_count = tags_used,
                                           .line_tags = line_tags,
                                           .language = language,
                                           .language_length = language_length};
    for (size_t i = 0; i < 4; ++i)
    {
        structure.identity[i] =
            (const unsigned char *)s->document_identity.data + s->identity_at[i];
        structure.identity_length[i] = s->identity_length[i];
    }
    structure.page_labels = s->page_labels.data;
    structure.page_label_count = s->page_labels.length;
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
    limits.storage_bytes -= bytes + mathml.capacity;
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
    /* A table's rows repeated after its breaks (LANGUAGE_12 §8) join the lines painted. */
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
                     ? repeat_build(s, allocator, order, first, logical, line_tags, tags, tags_used,
                                    destinations, destination_count, repeat_count, &repeats)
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
        if (held_bytes > limits.storage_bytes)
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
#if LITRYN_NATIVE_RASTER
    /* Image samples compressed by the pinned zlib (raster_image.h). */
    static const litryn_text_svg_deflate zlib_deflate = {
        litryn_raster_deflate_begin, litryn_raster_deflate_write, litryn_raster_deflate_end, NULL};
    limits.deflate = pdf ? &zlib_deflate : NULL;
#endif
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
        !s->children.length ? litryn_text_svg_publication_blank(
                                  allocator, placed.page_boxes, placed.pages,
                                  pixels.graphics ? pixels.graphics : s->graphics.data,
                                  s->graphics.length, pdf || page != SIZE_MAX ? bleed : NULL, page,
                                  &inks, s->limits.records, limits, out, &observed, paging)
        : pdf
            ? litryn_text_svg_publication_pdf(allocator, parts, s->children.length, painted,
                                              painted_count, graphics, s->graphics.length, bleed,
                                              &structure, &inks, s->limits.records - painted_count,
                                              limits, out, &observed)
        : page != SIZE_MAX
            ? litryn_text_svg_publication_page(allocator, parts, s->children.length, painted,
                                               painted_count, graphics, s->graphics.length, bleed,
                                               page, s->limits.records - painted_count, limits, out,
                                               &observed)
        : paging
            ? litryn_text_svg_publication_pages(allocator, parts, s->children.length, painted,
                                                painted_count, graphics, s->graphics.length,
                                                s->limits.records - painted_count, limits, out,
                                                &observed, paging)
            : litryn_text_svg_publication_fragment(
                  allocator, parts, s->children.length, painted, painted_count, graphics,
                  s->graphics.length, s->limits.records - painted_count, limits, out, &observed);
    pixels_release(allocator, &pixels);
    repeat_release(&repeats);
    const size_t held_mathml = mathml.capacity;
    SCENE_RELEASE();
#undef SCENE_RELEASE
    if (status == LITRYN_OK)
    {
        observed.peak_bytes += bytes + held_mathml;
        *work = observed;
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

/* Explicit canonical fields, never native struct bytes or pointer identities. */
typedef struct facts_writer
{
    litryn_vector bytes;
    size_t cap;
} facts_writer;

static litryn_result facts_bytes(facts_writer *w, const void *bytes, size_t length)
{
    if (length > w->cap - w->bytes.length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (w->bytes.data && length)
    {
        memcpy((unsigned char *)w->bytes.data + w->bytes.length, bytes, length);
    }
    w->bytes.length += length;
    return LITRYN_OK;
}

static litryn_result facts_words(facts_writer *w, const litryn_u64 *words, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        unsigned char bytes[8];
        for (unsigned j = 0; j < 8; ++j)
        {
            bytes[j] = (unsigned char)(words[i] >> (8 * j));
        }
        TRY(facts_bytes(w, bytes, sizeof(bytes)));
    }
    return LITRYN_OK;
}

#define FACTS(...) \
    do \
    { \
        const litryn_u64 values_[] = {__VA_ARGS__}; \
        TRY(facts_words(w, values_, sizeof(values_) / sizeof(values_[0]))); \
    } while (0)

static litryn_result facts_name(facts_writer *w, const char *name)
{
    const size_t length = strlen(name);
    FACTS(length);
    return facts_bytes(w, name, length);
}

static litryn_result facts_length(facts_writer *w, litryn_quantity_length length)
{
    FACTS(length.absolute.numerator, length.absolute.denominator, length.absolute.negative,
          length.em.numerator, length.em.denominator, length.em.negative);
    return LITRYN_OK;
}

/* An ink exactly (LANGUAGE_12 §5): its space, flags, spot ink and four channels. */
static litryn_result facts_ink(facts_writer *w, const litryn_ink *ink)
{
    TRY(facts_name(w, "<ink>"));
    FACTS(ink->space, ink->flags, ink->spot, ink->value[0], ink->value[1], ink->value[2],
          ink->value[3]);
    return LITRYN_OK;
}

static litryn_result facts_display(facts_writer *w, const litryn_text_display_view *v)
{
    FACTS(v->line_count, v->cluster_count, v->draw_count, v->display_length, v->overset);
    TRY(facts_bytes(w, v->display, v->display_length));
    for (size_t i = 0; i < v->line_count; ++i)
    {
        const litryn_glyph_geometry_line *l = &v->lines[i];
        const litryn_line_box *b = &v->line_boxes[i];
        FACTS(v->line_frames[i], l->composition_line, l->page, l->paragraph, l->logical_start,
              l->logical_length, (litryn_u64)l->block_start, (litryn_u64)l->baseline,
              (litryn_u64)l->block_end, (litryn_u64)l->logical_inline_advance,
              (litryn_u64)l->optical_inline_advance, (litryn_u64)l->inline_origin,
              (litryn_u64)l->left_protrusion, (litryn_u64)l->right_protrusion, l->first_cluster,
              l->cluster_count, l->first_glyph, l->glyph_count, (litryn_u64)b->left,
              (litryn_u64)b->top, (litryn_u64)b->right, (litryn_u64)b->bottom, b->page, b->order);
    }
    size_t page = 0;
    for (size_t i = 0; i < v->cluster_count; ++i)
    {
        const litryn_text_display_page_records *r = litryn_text_display_seek(v, &page, i, 0);
        const litryn_text_display_cluster c_value =
            litryn_text_display_page_cluster(r, i - r->first_cluster);
        const litryn_text_display_cluster *c = &c_value;
        const litryn_glyph_geometry_cluster *g = &c->geometry;
        FACTS(g->page, g->line, g->visual_ordinal, (litryn_u64)g->inline_start,
              (litryn_u64)g->shape_advance, (litryn_u64)g->word_space_delta,
              (litryn_u64)g->tracking_delta, (litryn_u64)g->fixed_tracking,
              (litryn_u64)g->inline_end, g->suppressed, g->display_empty, g->first_glyph,
              g->glyph_count, c->logical_start, c->logical_length, c->level, c->direction);
        /* Desired spacing (LANGUAGE_12 §6) only where some is set, so facts without it stay. */
        if (g->desired_word_space || g->desired_letter_spacing)
        {
            FACTS((litryn_u64)g->desired_word_space, (litryn_u64)g->desired_letter_spacing);
        }
        /* Maths' spaces in a justified line (LANGUAGE "Maths") likewise. */
        if (g->math_glue_delta)
        {
            FACTS((litryn_u64)g->math_glue_delta);
        }
    }
    page = 0;
    for (size_t i = 0; i < v->draw_count; ++i)
    {
        const litryn_text_display_page_records *r = litryn_text_display_seek(v, &page, i, 1);
        const litryn_text_draw d_value = litryn_text_display_page_draw(r, i - r->first_draw);
        const litryn_text_draw *d = &d_value;
        const litryn_text_draw_style *style = &r->styles[d->style - r->first_style];
        const litryn_glyph_geometry_glyph *g = &d->geometry;
        FACTS(g->page, g->line, g->cluster, g->glyph, g->face.value, (litryn_u64)g->inline_origin,
              (litryn_u64)g->block_origin, (litryn_u64)g->inline_advance,
              (litryn_u64)g->block_advance, g->horizontal_scale_numerator,
              g->horizontal_scale_denominator, (litryn_u64)(*style).materialized_size,
              (*style).units_per_em);
        TRY(facts_length(w, (*style).size));
        if (style->ink.space)
        {
            TRY(facts_ink(w, &style->ink));
        }
        /* A turned glyph (STATUS "Text on a path"), only where turned: its inline axis, and its
         * block axis's shear where it has one. */
        if (litryn_text_draw_style_turned(style))
        {
            int64_t shear[2];
            litryn_text_draw_style_shear(style, shear);
            FACTS((litryn_u64)style->axes[0], (litryn_u64)style->axes[1]);
            if (shear[0] || shear[1])
            {
                FACTS((litryn_u64)shear[0], (litryn_u64)shear[1]);
            }
        }
    }
    return LITRYN_OK;
}

static litryn_result facts_path(facts_writer *w, const litryn_path_segment *path, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        FACTS(path[i].verb, (litryn_u64)path[i].x[0], (litryn_u64)path[i].y[0],
              (litryn_u64)path[i].x[1], (litryn_u64)path[i].y[1], (litryn_u64)path[i].x[2],
              (litryn_u64)path[i].y[2]);
    }
    return LITRYN_OK;
}

/* A story set on a non-printing layer: every line it placed is in a non-printing frame. A story
 * is printing or not as a whole (one read partly in output is refused by the graph). */
static bool facts_hidden(const litryn_publishing_view *model, const litryn_text_display_view *v)
{
    for (size_t k = 0; k < v->line_count; ++k)
    {
        if (!model->frames[v->line_frames[k]].non_printing)
        {
            return false;
        }
    }
    return v->line_count != 0;
}

static litryn_result facts_emit(const litryn_native_scene *s, const litryn_publishing_view *model,
                                facts_writer *w)
{
    const child *children = s->children.data;
    litryn_inspection_view inspection;
    litryn_inspection_work work;
    TRY(litryn_native_inspection_get(s->inspection, &inspection, &work));
    /* A document with no story composed no text and so used no face. */
    const litryn_text_display_view *first = model->story_count ? &children[0].display : NULL;
    const size_t faces = first ? litryn_font_resources_count(first->resources) : 0;
    /* Output's paint: a record on a non-printing layer is not part of it (LANGUAGE_12 §12). */
    const litryn_text_svg_graphic *graphics = s->graphics.data;
    size_t kept = 0;
    for (size_t i = 0; i < s->graphics.length; ++i)
    {
        kept += !graphics[i].omitted;
    }
    /* Nor is its text: a non-printing story's facts are an empty display, and its lines none. */
    const litryn_native_scene_line *lines = s->lines.data;
    size_t kept_lines = 0;
    for (size_t i = 0; i < s->lines.length; ++i)
    {
        kept_lines += !lines[i].non_printing;
    }
    TRY(facts_bytes(w, "LTF1LE\0\0", 8));
    FACTS(model->page_count, model->story_count, model->frame_count, kept, kept_lines, faces);
    /* Print colour (LANGUAGE_12 §5): the spot inks and the CMYK profile's bytes, when any. */
    const litryn_spot_ink *spots = s->spots.data;
    for (size_t i = 0; i < s->spots.length; ++i)
    {
        TRY(facts_name(w, "<spot>"));
        TRY(facts_name(w, spots[i].name));
        FACTS(spots[i].fallback[0], spots[i].fallback[1], spots[i].fallback[2],
              spots[i].fallback[3]);
    }
    if (s->cmyk_profile.length)
    {
        TRY(facts_name(w, "<cmyk-profile>"));
        FACTS(s->cmyk_profile.length);
        TRY(facts_bytes(w, s->cmyk_profile.data, s->cmyk_profile.length));
    }
    for (size_t i = 0; i < faces; ++i)
    {
        litryn_font_resource resource;
        TRY(litryn_font_resources_get(first->resources, first->resource_namespace, i + 1,
                                      &resource));
        FACTS(resource.length, resource.face_index, resource.units_per_em, resource.glyph_count);
        TRY(facts_bytes(w, resource.bytes, resource.length));
    }
    for (size_t i = 0; i < model->page_count; ++i)
    {
        const litryn_publishing_page *p = &model->pages[i];
        const litryn_page_box *b = &inspection.page_boxes[i];
        TRY(facts_name(w, p->id));
        TRY(facts_length(w, p->width));
        TRY(facts_length(w, p->height));
        /* Its bleed by edge, and its slug when it has one. */
        bool uniform = !p->slug[0].absolute.numerator && !p->slug[1].absolute.numerator &&
                       !p->slug[2].absolute.numerator && !p->slug[3].absolute.numerator;
        for (size_t k = 1; k < 4; ++k)
        {
            const litryn_quantity_rational *edge = &p->bleed[k].absolute,
                                           *top = &p->bleed[0].absolute;
            uniform = uniform && edge->numerator == top->numerator &&
                      edge->denominator == top->denominator && edge->negative == top->negative &&
                      !p->bleed[k].em.numerator;
        }
        TRY(facts_length(w, p->bleed[0]));
        for (size_t k = 1; !uniform && k < 4; ++k)
        {
            TRY(facts_length(w, p->bleed[k]));
        }
        for (size_t k = 0; !uniform && k < 4; ++k)
        {
            TRY(facts_length(w, p->slug[k]));
        }
        FACTS((litryn_u64)b->paper_width, (litryn_u64)b->paper_height, (litryn_u64)b->body_left,
              (litryn_u64)b->body_top, (litryn_u64)b->body_right, (litryn_u64)b->body_bottom,
              (litryn_u64)b->consumed_flow_extent, b->source_page, b->blank, b->overfull);
    }
    for (size_t i = 0; i < model->frame_count; ++i)
    {
        const litryn_publishing_frame *f = &model->frames[i];
        TRY(facts_name(w, f->id));
        FACTS(f->page, f->story, f->next == SIZE_MAX ? UINT64_MAX : f->next, f->instance,
              f->columns, f->paint);
        for (size_t j = 0; j < LITRYN_PUBLISHING_FRAME_LENGTHS; ++j)
        {
            TRY(facts_length(w, f->lengths[j]));
        }
    }
    for (size_t i = 0; i < model->story_count; ++i)
    {
        const litryn_publishing_story *story = &model->stories[i];
        TRY(facts_name(w, story->id));
        TRY(facts_name(w, story->style_id));
        FACTS(story->instance, story->first_frame == SIZE_MAX ? UINT64_MAX : story->first_frame,
              story->line_oriented);
        if (facts_hidden(model, &children[i].display))
        {
            FACTS(0, 0, 0, 0, children[i].display.overset);
            continue;
        }
        TRY(facts_display(w, &children[i].display));
    }
    for (size_t i = 0; i < s->lines.length; ++i)
    {
        if (!lines[i].non_printing)
        {
            FACTS(lines[i].owner.story, lines[i].owner.local);
        }
    }
    /* A mask's ordinal counts its page's output definitions. */
    unsigned renumbered[64] = {0};
    unsigned seen = 0, written = 0;
    size_t on = SIZE_MAX;
    for (size_t i = 0; i < s->graphics.length; ++i)
    {
        const litryn_text_svg_graphic *g = &graphics[i];
        if (g->page != on)
        {
            on = g->page;
            seen = written = 0;
        }
        if (g->op == LITRYN_TEXT_SVG_MASK_OPEN)
        {
            REQUIRE(seen < 64);
            renumbered[seen++] = g->omitted ? 0 : ++written;
        }
        if (g->omitted)
        {
            continue;
        }
        if (g->op != LITRYN_TEXT_SVG_PAINT)
        {
            /* A scope is a composition fact: which, in what stream position, with what effects.
             * Everything an output could draw differently is here, in exact fixed values. */
            TRY(facts_name(w, g->op == LITRYN_TEXT_SVG_OPEN        ? "<scope>"
                              : g->op == LITRYN_TEXT_SVG_CLOSE     ? "</scope>"
                              : g->op == LITRYN_TEXT_SVG_MASK_OPEN ? "<mask>"
                                                                   : "</mask>"));
            FACTS(g->page, g->before_line);
            if (g->op == LITRYN_TEXT_SVG_OPEN)
            {
                const litryn_text_svg_scope *o = &g->scope;
                FACTS((litryn_u64)o->matrix.a, (litryn_u64)o->matrix.b, (litryn_u64)o->matrix.c,
                      (litryn_u64)o->matrix.d, (litryn_u64)o->matrix.e, (litryn_u64)o->matrix.f,
                      o->clipped, o->clip_count,
                      o->mask && o->mask <= seen ? renumbered[o->mask - 1] : 0u,
                      (litryn_u64)o->opacity);
                if (o->blend || o->isolated)
                {
                    FACTS(UINT64_C(0x626c656e64), o->blend, o->isolated); /* "blend" */
                }
                if (o->clip_even_odd)
                {
                    FACTS(UINT64_C(0x6576656e6f6464)); /* "evenodd" */
                }
                TRY(facts_path(w, o->clip, o->clip_count));
            }
            continue;
        }
        /* A story-anchored figure has no object in the tree: no name and no rank. Its identity
         * here is the page and line it paints before, and its digest. A record's source only
         * means a row on a paint. */
        const bool figure = g->source >= model->graphic_count + model->image_count;
        size_t page = g->page;
        unsigned rank = 0;
        if (!figure)
        {
            object_key(model, g->source, &page, &rank);
        }
        /* A drawn shape or an image has no id (LANGUAGE_12 §3): its rank is its identity. */
        TRY(facts_name(w, ""));
        FACTS(g->page, g->before_line, rank, g->line, (litryn_u64)g->left, (litryn_u64)g->top,
              (litryn_u64)g->right, (litryn_u64)g->bottom, (litryn_u64)g->stroke, g->rgb[0],
              g->rgb[1], g->rgb[2], g->image.encoded != NULL);
        if (g->path)
        {
            FACTS(g->path_count);
            TRY(facts_path(w, g->path, g->path_count));
        }
        if (g->outline_count)
        {
            /* An ellipse's or a stroked rectangle's own outline, and whether it is stroked. */
            FACTS(g->outline_count, g->outlined);
            TRY(facts_path(w, g->outline, g->outline_count));
        }
        if (g->head)
        {
            TRY(facts_name(w, "<head>")); /* An arrowhead, after its stroke. */
        }
        if (g->ink.space || g->overprint)
        {
            /* What its paint prints as, and whether it overprints (LANGUAGE_12 §5). */
            TRY(facts_ink(w, &g->ink));
            FACTS(g->overprint);
        }
        for (size_t k = 0; k < g->gradient.count; ++k)
        {
            if (g->gradient.ink[k].space)
            {
                FACTS(k);
                TRY(facts_ink(w, &g->gradient.ink[k]));
            }
        }
        if (g->even_odd || g->miter || g->gradient.placed)
        {
            /* A placed SVG's: an even-odd fill, a miter limit, a gradient's own geometry. */
            TRY(facts_name(w, "<svg>"));
            FACTS(g->even_odd, (litryn_u64)g->miter, g->gradient.placed,
                  (litryn_u64)g->gradient.geometry[0], (litryn_u64)g->gradient.geometry[1],
                  (litryn_u64)g->gradient.geometry[2], (litryn_u64)g->gradient.geometry[3]);
        }
        if (g->cap || g->join || g->align || g->dash_count)
        {
            /* A stroke's line other than butt, mitred, centred and solid (LANGUAGE_12 §5). */
            TRY(facts_name(w, "<line>"));
            FACTS(g->cap, g->join, g->align, g->dash_count);
            for (size_t k = 0; k < g->dash_count; ++k)
            {
                FACTS((litryn_u64)g->dash[k]);
            }
        }
        if (g->image.encoded)
        {
            TRY(facts_bytes(w, g->image.digest, 32));
            /* A placed page: which, and the name its preview box shows. */
            FACTS(g->image.format, g->image.pdf_page, g->image.pdf_box, strlen(g->image.name));
            TRY(facts_bytes(w, (const unsigned char *)g->image.name, strlen(g->image.name)));
            for (size_t j = 0; j < 4; ++j)
            {
                FACTS((litryn_u64)g->image.clip[j], (litryn_u64)g->image.image[j]);
            }
            if (g->image.interpolate)
            {
                TRY(facts_name(w, "<effect>")); /* A shadow's or a glow's pixels. */
            }
        }
    }
    /* A table's rows painted again after its breaks (LANGUAGE_12 §8): which lines, where. */
    for (size_t i = 0; i < s->children.length; ++i)
    {
        const litryn_native_presentation *owner = children[i].owner;
        const litryn_native_table_repeat *r = owner ? owner->table_repeats.data : NULL;
        for (size_t k = 0; r && k < owner->table_repeats.length; ++k)
        {
            TRY(facts_name(w, "<repeat>"));
            FACTS(i, r[k].line, r[k].anchor, r[k].page, (litryn_u64)r[k].inline_offset,
                  (litryn_u64)r[k].block_offset, r[k].after);
        }
    }
    return LITRYN_OK;
}

#undef FACTS

static litryn_result scene_model(const litryn_native_scene *s, const litryn_source *source,
                                 const litryn_authored_result *authored,
                                 const litryn_publishing *publishing, litryn_publishing_view *out)
{
    REQUIRE(s && source && authored && publishing && out);
    litryn_publishing_view model;
    TRY(litryn_publishing_get(publishing, &model));
    REQUIRE(model.source_id.value == s->identity.source && model.revision == s->identity.revision &&
            model.story_count == s->children.length);
    const child *children = s->children.data;
    for (size_t i = 0; i < model.story_count; ++i)
    {
        child checked;
        TRY(child_check(source, authored, publishing, &model, i, s->identity.frame,
                        children[i].owner, children[i].retained, &checked));
    }
    *out = model;
    return LITRYN_OK;
}

litryn_result litryn_native_scene_preflight(const litryn_native_scene *s,
                                            const litryn_source *source,
                                            const litryn_authored_result *authored,
                                            const litryn_publishing *publishing,
                                            litryn_native_preflight *out)
{
    REQUIRE(out);
    litryn_publishing_view model;
    TRY(scene_model(s, source, authored, publishing, &model));
    litryn_native_preflight report = {
        .pages = model.page_count, .stories = model.story_count, .allocator = s->caller};
    if (model.story_count > SIZE_MAX / sizeof(unsigned))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (model.story_count)
    {
        TRY(litryn_allocate(s->caller, model.story_count * sizeof(unsigned), _Alignof(unsigned),
                            (void **)&report.flags));
    }
    const child *children = s->children.data;
    for (size_t i = 0; i < model.story_count; ++i)
    {
        unsigned flags = 0;
        if (model.stories[i].first_frame == SIZE_MAX)
        {
            flags |= LITRYN_NATIVE_PROOF_UNPLACED;
        }
        if (children[i].owner->layout.overset)
        {
            flags |= LITRYN_NATIVE_PROOF_OVERSET;
        }
        if (children[i].owner->layout.overfull_lines)
        {
            flags |= LITRYN_NATIVE_PROOF_OVERFULL;
        }
        for (size_t page = 0; page < children[i].inspection.pages; ++page)
        {
            if (children[i].inspection.page_boxes[page].overfull)
            {
                flags |= LITRYN_NATIVE_PROOF_OVERFULL;
            }
        }
        if (i == 0 &&
            (s->evaluated_semantics ? s->evaluated_issues
                                    : litryn_publishing_semantics(publishing)->issues.length))
        {
            flags |= LITRYN_NATIVE_PROOF_SEMANTIC;
        }
        report.flags[i] = flags;
        report.blocked += flags != 0;
    }
    *out = report;
    return LITRYN_OK;
}

void litryn_native_preflight_release(litryn_native_preflight *report)
{
    if (report && report->flags)
    {
        litryn_deallocate(report->allocator, report->flags, report->stories * sizeof(unsigned),
                          _Alignof(unsigned));
    }
    if (report)
    {
        report->flags = NULL;
    }
}

void litryn_native_scene_evaluated_issues(litryn_native_scene *s, size_t count)
{
    s->evaluated_semantics = true;
    s->evaluated_issues = count;
}

litryn_result litryn_native_scene_explain(const litryn_native_scene *s, const litryn_source *source,
                                          const litryn_authored_result *authored,
                                          const litryn_publishing *publishing,
                                          unsigned flow_outcome, size_t flow_failed,
                                          litryn_vector *out)
{
    REQUIRE(s && source && authored && publishing && out);
    litryn_publishing_view model;
    TRY(scene_model(s, source, authored, publishing, &model));
    const child *children = s->children.data;
    for (size_t story = 0; story < s->children.length; ++story)
    {
        const child *c = &children[story];
        const litryn_native_placement *placements = c->owner->placements.data;
        const size_t count = c->owner->placements.length;
        const litryn_text_display_view *d = &c->display;
        size_t last_paragraph = SIZE_MAX;
        size_t last_frame = SIZE_MAX;
        for (size_t k = 0; d->line_frames && count && k < d->line_count; ++k)
        {
            const size_t line = d->source_lines ? d->source_lines[k] : k;
            const size_t paragraph = d->lines[line].paragraph;
            const size_t frame = d->line_frames[line];
            REQUIRE(paragraph < count && frame < model.frame_count);
            const litryn_native_placement *p = &placements[paragraph];
            const bool first = paragraph != last_paragraph;
            litryn_native_explanation e = {.story = story,
                                           .paragraph = paragraph,
                                           .line = line,
                                           .page = model.frames[frame].page,
                                           .source = p->source,
                                           .length = p->length};
            bool add = false;
            if (first && p->composed.reason && p->composed.floor)
            {
                const litryn_native_placement *cause =
                    p->composed.cause < count ? &placements[p->composed.cause] : p;
                e.kind = LITRYN_NATIVE_EXPLAIN_KEEP;
                e.reason = p->composed.reason;
                e.cause_source = cause->source;
                e.cause_length = cause->length;
                e.minimum = p->composed.reason == 3 ? cause->keep.minimum_after
                                                    : cause->keep.minimum_before;
                add = true;
            }
            else if (first && p->transition)
            {
                e.kind = LITRYN_NATIVE_EXPLAIN_BREAK_BEFORE;
                e.reason = p->transition;
                add = true;
            }
            else if (last_frame != SIZE_MAX && frame != last_frame)
            {
                e.kind = LITRYN_NATIVE_EXPLAIN_REGION_FULL;
                add = true;
            }
            if (add && !p->generated)
            {
                TRY(litryn_vector_append(out, &e, 1));
            }
            last_paragraph = paragraph;
            last_frame = frame;
        }
        if (c->owner->layout.overset)
        {
            /* The first unplaced paragraph, or the last placed one when it split. */
            size_t paragraph = last_paragraph == SIZE_MAX ? 0 : last_paragraph;
            if (last_paragraph != SIZE_MAX && paragraph + 1 < count)
            {
                ++paragraph;
            }
            const litryn_authored_origin whole = model.stories[story].whole;
            size_t flow = SIZE_MAX;
            for (size_t f = 0; f < model.sequence_count; ++f)
            {
                flow = model.sequences[f].story == story ? f : flow;
            }
            const unsigned reason =
                flow == SIZE_MAX || flow != flow_failed     ? LITRYN_NATIVE_OVERSET_RAN_OUT
                : flow_outcome == LITRYN_NATIVE_FLOW_LIMIT  ? LITRYN_NATIVE_OVERSET_FLOW_LIMIT
                : flow_outcome == LITRYN_NATIVE_FLOW_SEARCH ? LITRYN_NATIVE_OVERSET_SEARCH
                                                            : LITRYN_NATIVE_OVERSET_LINE_TALLER;
            const litryn_native_explanation e = {
                .kind = LITRYN_NATIVE_EXPLAIN_OVERSET,
                .reason = reason,
                .story = story,
                .paragraph = paragraph,
                .line = SIZE_MAX,
                .page = SIZE_MAX,
                .source = count ? placements[paragraph].source : whole.start,
                .length = count ? placements[paragraph].length : whole.length};
            TRY(litryn_vector_append(out, &e, 1));
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_native_scene_facts(const litryn_native_scene *s, const litryn_source *source,
                                        const litryn_authored_result *authored,
                                        const litryn_publishing *publishing,
                                        litryn_allocator allocator, size_t cap, litryn_vector *out)
{
    REQUIRE(s && source && authored && publishing && out && cap &&
            litryn_allocator_is_valid(allocator));
    litryn_publishing_view model;
    TRY(scene_model(s, source, authored, publishing, &model));
    facts_writer w = {.cap = cap};
    TRY(litryn_vector_init(&w.bytes, allocator, 1, 1));
    /* Count before one bounded vector reservation; neither pass changes any input owner. */
    litryn_result status = facts_emit(s, &model, &w);
    const size_t length = w.bytes.length;
    w.bytes.length = 0;
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve(&w.bytes, length);
    }
    if (status == LITRYN_OK)
    {
        status = facts_emit(s, &model, &w);
    }
    if (status != LITRYN_OK)
    {
        litryn_vector_destroy(&w.bytes);
        return status;
    }
    *out = w.bytes;
    return LITRYN_OK;
}

/* The resolution a picture's pixels print at along one of its axes: `pixels` over the axis's
 * length on the page, the image's own `length` mapped by the linear part of `map` (Q31.32), in
 * pixels per inch, rounded down. The quotient is formed in binary64 from the exact integers, so
 * the same scene gives the same number everywhere; zero for an axis mapped to nothing. */
static uint32_t axis_ppi(const litryn_affine *map, bool horizontal, litryn_layout_unit length,
                         uint32_t pixels)
{
    const double one = (double)LITRYN_AFFINE_ONE;
    const double x = (double)(horizontal ? map->a : map->c) / one * (double)length / one;
    const double y = (double)(horizontal ? map->b : map->d) / one * (double)length / one;
    const double squared = x * x + y * y; /* Inches, squared. */
    if (!(squared > 0))
    {
        return 0;
    }
    /* The largest p with p * p * squared <= pixels * pixels. */
    const double target = (double)pixels * (double)pixels;
    uint64_t low = 0, high = UINT32_MAX;
    while (low < high)
    {
        const uint64_t mid = low + (high - low + 1) / 2;
        if ((double)mid * (double)mid * squared <= target)
        {
            low = mid;
        }
        else
        {
            high = mid - 1;
        }
    }
    return (uint32_t)low;
}

static void pdfx_problem(litryn_native_pdfx_problem *problems, size_t cap, size_t *count,
                         litryn_publishing_hint hint, litryn_authored_origin origin)
{
    if (*count < cap)
    {
        problems[*count] = (litryn_native_pdfx_problem){hint, origin};
    }
    ++*count;
}

/* Where X-4 output's warnings go (litryn_native_scene_pdfx): none when count is NULL. */
typedef struct pdfx_warnings
{
    litryn_native_pdfx_warning *at;
    size_t cap, *count;
} pdfx_warnings;

/* An ICC profile of version 4.3 or 4.4 (icc.h), written with a warning at its place. */
static void pdfx_warn(pdfx_warnings w, uint32_t version, litryn_authored_origin origin)
{
    if (!w.count || !litryn_icc_version_pdfx_newer(version))
    {
        return;
    }
    if (*w.count < w.cap)
    {
        w.at[*w.count] = (litryn_native_pdfx_warning){
            {LITRYN_PUBLISHING_WARNING_PDFX_ICC_VERSION, origin}, version};
    }
    ++*w.count;
}

/* An origin written, or none (zero length: absent). */
static litryn_authored_origin pdfx_written(litryn_authored_origin origin)
{
    return origin.length ? origin : (litryn_authored_origin){.start = SIZE_MAX};
}

/* Record i's file: at the page tree's \image that is this record, else at the first naming it. */
static litryn_authored_origin pdfx_image_at(const litryn_publishing_view *view,
                                            const litryn_text_svg_graphic *record)
{
    litryn_authored_origin at = {.start = SIZE_MAX};
    const size_t own = record->source - view->graphic_count;
    if (record->source >= view->graphic_count && own < view->image_count &&
        !memcmp(view->resources[view->images[own].resource].digest, record->image.digest, 32))
    {
        at = view->images[own].file;
    }
    for (size_t k = 0; k < view->image_count && at.start == SIZE_MAX; ++k)
    {
        if (!memcmp(view->resources[view->images[k].resource].digest, record->image.digest, 32))
        {
            at = view->images[k].file;
        }
    }
    return at;
}

/* Whether an earlier painted record than i shows the same file (and, for a PDF, page and box). */
static bool pdfx_earlier(const litryn_text_svg_graphic *records, size_t i)
{
    const litryn_text_svg_image *im = &records[i].image;
    for (size_t k = 0; k < i; ++k)
    {
        const litryn_text_svg_image *other = &records[k].image;
        if (records[k].op == LITRYN_TEXT_SVG_PAINT && !records[k].omitted && other->encoded &&
            other->format == im->format && other->pdf_page == im->pdf_page &&
            other->pdf_box == im->pdf_box && !memcmp(other->digest, im->digest, sizeof(im->digest)))
        {
            return true;
        }
    }
    return false;
}

/* Pages past PDF's 14,400 units (200 inches) on a side, bleed and slug included, which PDF/X-4
 * takes as the limit it is: each \page so written, each \paginate once, at its declaration. */
static litryn_result pdfx_pages(const litryn_native_scene *s, const litryn_publishing_view *view,
                                litryn_allocator a, litryn_native_pdfx_problem *problems,
                                size_t cap, size_t *count)
{
    if (s->bleed_status != LITRYN_OK)
    {
        return LITRYN_OK; /* No PDF is written (litryn_native_scene_pdf says why). */
    }
    litryn_inspection_view inspection;
    litryn_inspection_work work;
    TRY(litryn_native_inspection_get(s->inspection, &inspection, &work));
    REQUIRE(inspection.pages == s->bleed.length);
    const bool mapped = view->page_count == inspection.pages;
    bool *reported = NULL;
    const size_t flows = mapped ? view->sequence_count : 0;
    if (flows)
    {
        TRY(litryn_allocate(a, flows, 1, (void **)&reported));
        memset(reported, 0, flows);
    }
    const litryn_text_svg_page_extent *reach = s->bleed.data;
    const litryn_layout_unit most = (litryn_layout_unit)200 << 32;
    for (size_t p = 0; p < inspection.pages; ++p)
    {
        const litryn_page_box *box = &inspection.page_boxes[p];
        const litryn_text_svg_page_extent *e = &reach[p];
        /* Each term is a page's paper or reach, far inside int64's range. */
        if (box->paper_width + e->media[1] + e->media[3] <= most &&
            box->paper_height + e->media[0] + e->media[2] <= most)
        {
            continue;
        }
        litryn_authored_origin at = {.start = SIZE_MAX};
        if (mapped)
        {
            const litryn_publishing_page *page = &view->pages[p];
            const size_t flow = page->sequence;
            if (flow < flows && reported[flow])
            {
                continue;
            }
            if (flow < flows)
            {
                reported[flow] = true;
            }
            at = pdfx_written(flow < flows ? view->sequences[flow].declaration : page->declaration);
        }
        pdfx_problem(problems, cap, count, LITRYN_PUBLISHING_HINT_PDFX_PAGE_SIZE, at);
    }
    if (reported)
    {
        litryn_deallocate(a, reported, flows, 1);
    }
    return LITRYN_OK;
}

litryn_result litryn_native_scene_pdfx(const litryn_native_scene *s,
                                       const litryn_publishing *publishing, litryn_allocator a,
                                       litryn_native_pdfx_problem *problems, size_t cap,
                                       size_t *count, litryn_native_pdfx_warning *warnings,
                                       size_t warning_cap, size_t *warning_count)
{
    litryn_publishing_view view;
    if (!s || !publishing || !count || (cap && !problems) || (warning_cap && !warnings) ||
        !litryn_allocator_is_valid(a) || litryn_publishing_get(publishing, &view) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *count = 0;
    if (warning_count)
    {
        *warning_count = 0;
    }
    const pdfx_warnings warned = {warnings, warning_cap, warning_count};
    /* What the document lacks is at its \document, unlocated with none to write it in. */
    const litryn_authored_origin document = pdfx_written(view.document_origin);
    if (!s->cmyk_profile.length)
    {
        pdfx_problem(problems, cap, count, LITRYN_PUBLISHING_HINT_PDFX_PROFILE, document);
    }
    else if (!litryn_text_svg_pdfx_profile(s->cmyk_profile.data, s->cmyk_profile.length))
    {
        pdfx_problem(problems, cap, count, LITRYN_PUBLISHING_HINT_PDFX_OUTPUT_PROFILE,
                     view.cmyk_profile_origin);
    }
    else
    {
        const unsigned char *b = s->cmyk_profile.data; /* Its header is whole (132 bytes). */
        pdfx_warn(warned,
                  (uint32_t)b[8] << 24 | (uint32_t)b[9] << 16 | (uint32_t)b[10] << 8 | b[11],
                  view.cmyk_profile_origin);
    }
    if (!s->identity_length[0])
    {
        pdfx_problem(problems, cap, count, LITRYN_PUBLISHING_HINT_PDFX_TITLE, document);
    }
    /* A string may write a control character as \u{...}, which XML cannot carry: at each field's
     * value so written. */
    for (size_t i = 0; i < 4; ++i)
    {
        if (!litryn_text_svg_pdfx_text((const unsigned char *)s->document_identity.data +
                                           s->identity_at[i],
                                       s->identity_length[i]))
        {
            pdfx_problem(problems, cap, count, LITRYN_PUBLISHING_HINT_PDFX_IDENTITY,
                         pdfx_written(view.identity_origin[i]));
        }
    }
    TRY(pdfx_pages(s, &view, a, problems, cap, count));
    /* Each image printed, once by its file (a placed PDF by its file, page and box), at its
     * \image: an embedded ICC profile of a version X-4 does not take, or of 4.3 or 4.4 (a
     * warning); a placed PDF page's content. */
    const litryn_text_svg_graphic *records = s->graphics.data;
    for (size_t i = 0; i < s->graphics.length; ++i)
    {
        const litryn_text_svg_image *im = &records[i].image;
        if (records[i].op != LITRYN_TEXT_SVG_PAINT || records[i].omitted || !im->encoded ||
            pdfx_earlier(records, i))
        {
            continue;
        }
        if (im->format != LITRYN_TEXT_SVG_PDF)
        {
            if (!litryn_text_svg_pdfx_image(im))
            {
                pdfx_problem(problems, cap, count, LITRYN_PUBLISHING_HINT_PDFX_IMAGE_PROFILE,
                             pdfx_image_at(&view, &records[i]));
            }
            else if (im->colour.space == LITRYN_IMAGE_ICC)
            {
                pdfx_warn(warned, im->colour.profile_version, pdfx_image_at(&view, &records[i]));
            }
            continue;
        }
        unsigned flags = 0;
        litryn_pdf_refusal why;
        const litryn_result read =
            litryn_pdf_page_pdfx(a, im->encoded, im->bytes, im->pdf_page ? im->pdf_page : 1,
                                 (litryn_pdf_box)im->pdf_box, SIZE_MAX, &flags, &why);
        if (read == LITRYN_ERROR_OUT_OF_MEMORY)
        {
            return read;
        }
        if (read != LITRYN_OK)
        {
            flags = LITRYN_PDF_X_UNREAD;
        }
        const litryn_authored_origin at = pdfx_image_at(&view, &records[i]);
        static const litryn_publishing_hint hints[3] = {
            LITRYN_PUBLISHING_HINT_PDFX_PLACED_RGB, LITRYN_PUBLISHING_HINT_PDFX_PLACED_FORBIDDEN,
            LITRYN_PUBLISHING_HINT_PDFX_PLACED_UNREAD};
        for (unsigned bit = 0; bit < 3; ++bit)
        {
            if (flags & (1u << bit))
            {
                pdfx_problem(problems, cap, count, hints[bit], at);
            }
        }
        /* Its profiles of 4.3 and 4.4, one warning a version. */
        if (flags & LITRYN_PDF_X_ICC_43)
        {
            pdfx_warn(warned, 0x04300000u, at);
        }
        if (flags & LITRYN_PDF_X_ICC_44)
        {
            pdfx_warn(warned, 0x04400000u, at);
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_native_scene_image_uses(const litryn_native_scene *s, litryn_allocator a,
                                             litryn_vector *out)
{
    if (!s || !out || !litryn_allocator_is_valid(a))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_svg_graphic *records = s->graphics.data;
    litryn_vector maps, uses;
    TRY(litryn_vector_init(&maps, a, sizeof(litryn_affine), _Alignof(litryn_affine)));
    litryn_result r = litryn_vector_init(&uses, a, sizeof(litryn_native_image_use),
                                         _Alignof(litryn_native_image_use));
    const litryn_affine identity = litryn_affine_identity();
    r = r == LITRYN_OK ? litryn_vector_append(&maps, &identity, 1) : r;
    size_t masked = 0; /* MASK_OPENs open: a mask's pictures are not seen as pictures. */
    for (size_t i = 0; r == LITRYN_OK && i < s->graphics.length; ++i)
    {
        const litryn_text_svg_graphic *g = &records[i];
        const litryn_affine *top = (const litryn_affine *)maps.data + maps.length - 1;
        if (g->op == LITRYN_TEXT_SVG_OPEN || g->op == LITRYN_TEXT_SVG_MASK_OPEN)
        {
            litryn_affine next;
            masked += g->op == LITRYN_TEXT_SVG_MASK_OPEN;
            r = litryn_affine_multiply(top, &g->scope.matrix, &next);
            r = r == LITRYN_OK ? litryn_vector_append(&maps, &next, 1) : r;
            continue;
        }
        if (g->op == LITRYN_TEXT_SVG_CLOSE || g->op == LITRYN_TEXT_SVG_MASK_CLOSE)
        {
            if (maps.length < 2 || (g->op == LITRYN_TEXT_SVG_MASK_CLOSE && !masked))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            masked -= g->op == LITRYN_TEXT_SVG_MASK_CLOSE;
            --maps.length;
            continue;
        }
        if (masked || !g->image.encoded || g->image.interpolate ||
            (g->image.format != LITRYN_TEXT_SVG_PNG && g->image.format != LITRYN_TEXT_SVG_JPEG &&
             g->image.format != LITRYN_TEXT_SVG_TIFF))
        {
            continue;
        }
        /* The picture as shown: EXIF's orientations 5 to 8 turn its stored axes. */
        const bool turned = g->image.colour.orientation >= 5;
        const uint32_t wide = turned ? g->image.height : g->image.width;
        const uint32_t tall = turned ? g->image.width : g->image.height;
        litryn_native_image_use use = {.page = g->page, .source = g->source, .omitted = g->omitted};
        memcpy(use.digest, g->image.digest, sizeof(use.digest));
        use.ppi[0] = axis_ppi(top, true, g->image.image[2] - g->image.image[0], wide);
        use.ppi[1] = axis_ppi(top, false, g->image.image[3] - g->image.image[1], tall);
        r = litryn_vector_append(&uses, &use, 1);
    }
    litryn_vector_destroy(&maps);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&uses);
        return r;
    }
    litryn_vector_destroy(out);
    *out = uses;
    return LITRYN_OK;
}
