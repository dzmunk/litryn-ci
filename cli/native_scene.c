#include "native_scene.h"
#include "effect_raster.h"
#include "glyph_geometry.h"
#include "icc.h"
#include "integer_ratio.h"
#include "library.h"
#include "math_mathml.h"
#include "native_publication.h"
#include "page_geometry.h"
#include "png_header.h"
#include "resource_digest.h"
#include "turn_map.h"
#include "typesetting_harfbuzz.h"
#include "utf8.h"
#include <math.h>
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

/* A page, frame, story or paginate a link names (LANGUAGE §12), found when the scene is built:
 * a page's, whole; a frame's top left on its page, as its x and y place it; a story's (a paginate's
 * text's) first placed line. */
typedef struct scene_place
{
    const char *label; /* Its link's, in the presentation that holds the link. */
    litryn_publishing_element kind;
    size_t row;    /* Its page, else its story. */
    int64_t at[2]; /* A frame's x and y, Q31.32 inches. */
} scene_place;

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
    /* Each stroke's dash and each gradient's stops its records borrow
     * (litryn_text_svg_graphic.dash, litryn_text_svg_gradient.stops): one litryn_vector of
     * litryn_layout_unit or litryn_gradient_stop per list, never grown once made. */
    litryn_vector held;
    litryn_effect_cache *effect_cache; /* Borrowed while the scene is built; NULL for none. */
    bool effect_verify;
    litryn_native_scene_refusal *refusal; /* The caller's, while the scene is built; or NULL. */
    /* The document's faces, which set a placed SVG's runs (svg_run), and their outlines, opened at
     * the first run; borrowed while the scene is built. */
    litryn_font_opentype *fonts;
    litryn_text_svg_outlines *faces;
    /* Children in reading order: the graph's own stories by the semantic index's order, then
     * repeated furniture, which nothing reads as the document's text. */
    size_t *reading; /* One per child, allocated with the scene (DEVELOPMENT "No artificial limits":
                        no table). */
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
    /* litryn_text_svg_page_label, one per page, each label held whole in `labels`. */
    litryn_vector page_labels;
    litryn_held_text labels;
    litryn_vector places; /* scene_place, one per element id a link names. */
    /* Where each copy of a use of an artwork holding text written in text stands
     * (litryn_publishing_text_place), found from the stories' figures (collect_text_places). */
    litryn_vector text_places;
    /* Where each object written in text with a wrap stands (litryn_publishing_anchor_wrap), found
     * from the stories' figures (collect_anchor_wraps). */
    litryn_vector anchor_wraps;
    /* The document's spot inks and its CMYK profile's bytes, copied from the graph and its bank
     * for PDF (LANGUAGE §5); an empty profile is device CMYK. */
    litryn_vector spots, cmyk_profile;
    litryn_native_inspection *inspection;
    litryn_native_edit *interaction;
    /* One story laid out in its own order: these are that story's own, borrowed (see assemble). */
    bool borrowed;
};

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
/* A shaded group's paint state (paint_stream's shade_* fields). */
typedef struct shade_level
{
    size_t images[LITRYN_PUBLISHING_SHADES + 1], inner;
    const litryn_publishing_effect *effect;
    bool device;
    litryn_affine map;
    litryn_publishing_hint refused;
} shade_level;

/* A paragraph box on a line bent onto a path (paint_bent_box): what bends its outlines, which its
 * records are drawn in line space and bent on their way into the stream (bend_add). */
typedef struct box_bend
{
    litryn_publishing_path path;
    const litryn_path_chord *chords;
    size_t chord_count;
    litryn_layout_unit left, anchor; /* The line's unbent start and its anchor line. */
    litryn_layout_unit bounds[4];    /* The whole box bent, left, top, right and bottom. */
} box_bend;

typedef struct paint_stream
{
    litryn_native_scene *s;
    const litryn_publishing_view *model;
    const litryn_publishing *publishing; /* Its graph, borrowed: a path frame's path. */
    /* While a paragraph box on a path paints (paint_bent_box): how its records bend. */
    const box_bend *bend;
    litryn_raster_image *const *resources;
    size_t resource_count;
    const litryn_path_segment *paths; /* The scene's copy of the graph's table. */
    /* The lists the lines being painted name (litryn_line_value.dash): the graph's, or a
     * presentation's while its paragraph boxes and tables paint. */
    const litryn_stop_table *stops;
    size_t page, before, next_source;
    unsigned masks; /* Mask definitions on this page, so far. */
    bool figure;    /* What is added now paints a story's figure. */
    /* And that figure is an object in its line's text, at this logical byte of its display
     * (litryn_text_svg_graphic.in_text). */
    bool in_text;
    size_t in_text_logical;
    bool non_printing; /* What is added now is on a non-printing layer: shown, never output. */
    bool boxes;        /* Some story has a paragraph box (LANGUAGE §6) or a table (§8). */
    size_t frame;      /* The paint position plus one of the frame whose own paint is added now. */
    /* While a table's rule paints (LANGUAGE §8): the table's box, left, top, right and bottom,
     * which a gradient rule spans (edge_gradient); NULL otherwise. */
    const litryn_layout_unit *edge_span;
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
    /* The innermost shaded group open now, if any: its effects' image records, waiting for its
     * content, and its inner scope's record (its own mask's definition's, when it has one). */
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
    /* The shaded groups open around the innermost, outermost first: each one's state above, kept
     * while a group inside it paints its own effects (which its records then hold), restored when
     * that group closes. Their records all stand before the inner group's, so nothing the inner
     * one moves shifts them. */
    shade_level outer[2 * LITRYN_PUBLISHING_GROUP_DEPTH + 4];
    unsigned outer_count;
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

static litryn_result bend_add(paint_stream *t, const litryn_text_svg_graphic *paint);

static litryn_result stream_add(paint_stream *t, const litryn_text_svg_graphic *paint)
{
    if (t->bend && paint->op == LITRYN_TEXT_SVG_PAINT)
    {
        return bend_add(t, paint);
    }
    litryn_native_scene *s = t->s;
    size_t counted = 0;
    TRY(records(s, 1, &counted));
    litryn_text_svg_graphic stamped = *paint;
    stamped.figure = t->figure;
    stamped.in_text = t->figure && t->in_text;
    stamped.in_text_logical = stamped.in_text ? t->in_text_logical : 0;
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

static litryn_result effect_refused(paint_stream *t, litryn_authored_origin at,
                                    litryn_publishing_hint hint);

/* A placed SVG's run as its shaper sets it: its glyphs and the face's units per em. */
typedef struct run_glyphs
{
    litryn_vector glyphs; /* litryn_typesetting_shaper_glyph */
    litryn_u32 upem;
    litryn_typesetting_script script; /* The run's one script (svg_shape). */
} run_glyphs;

static litryn_result run_emit(void *sink, const litryn_typesetting_shaper_glyph *glyphs,
                              size_t count, litryn_u32 upem, litryn_u32 capabilities)
{
    (void)capabilities;
    run_glyphs *g = sink;
    g->upem = upem;
    return litryn_vector_append(&g->glyphs, glyphs, count);
}

/* A placed SVG's run of text as the document sets its own text: the declared face the
 * graph found for it (litryn_publishing_svg_face), resolved and shaped by the document's own font
 * provider and shaper, one left-to-right run of one script on one line. Its bytes are shaped in
 * pieces from each of `breaks` (`count` offsets, ascending, the first zero) to the next, each
 * piece alone, their glyphs appended to `shaped` with clusters from the run's start; *face the
 * face, *set whether the face sets the run (a character it has no glyph for, text of right-to-left
 * or of more than one script do not). */
static litryn_result svg_shape(paint_stream *t, const litryn_svg_drawing *d,
                               const litryn_svg_item *it, const size_t *breaks, size_t count,
                               run_glyphs *shaped, litryn_typesetting_font *face, bool *set)
{
    litryn_native_scene *s = t->s;
    const litryn_publishing_view *model = t->model;
    size_t row = SIZE_MAX;
    litryn_publishing_svg_face(model->fonts, model->font_count, d->text + it->family_first,
                               it->family_length, it->weight, it->italic, &row);
    REQUIRE(row != SIZE_MAX); /* The graph admits only runs a declared face sets (svg_faces). */
    const litryn_publishing_font *font = &model->fonts[row];
    const unsigned char *utf8 = (const unsigned char *)d->text + it->text_first;
    const size_t length = it->text_length;
    *set = false;
    *face = (litryn_typesetting_font){0};
    TRY(charge(s, length));
    litryn_vector scalars, codepoints;
    TRY(litryn_vector_init(&scalars, s->allocator, sizeof(litryn_typesetting_display_scalar),
                           _Alignof(litryn_typesetting_display_scalar)));
    litryn_result r =
        litryn_vector_init(&codepoints, s->allocator, sizeof(litryn_u32), _Alignof(litryn_u32));
    litryn_utf8_decoder decoder = {.valid = true};
    size_t start = 0;
    for (size_t i = 0; r == LITRYN_OK && i < length; ++i)
    {
        if (litryn_utf8_decode_byte(&decoder, utf8[i]))
        {
            const litryn_typesetting_display_scalar scalar = {litryn_utf8_decoded_scalar(&decoder),
                                                              start, i + 1 - start};
            r = litryn_vector_append(&scalars, &scalar, 1);
            r = r == LITRYN_OK ? litryn_vector_append(&codepoints, &scalar.value, 1) : r;
            start = i + 1;
        }
        r = r == LITRYN_OK && !decoder.valid ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    }
    REQUIRE(r != LITRYN_OK || start == length); /* The reader keeps UTF-8. */
    litryn_typesetting_script script = {{0}};
    bool single = false;
    r = r == LITRYN_OK
            ? litryn_typesetting_line_script(codepoints.data, codepoints.length, &script, &single)
            : r;
    shaped->script = script;
    /* Letters spaced apart take no optional ligature (CSS Text 3 §8.2); a cluster the face forms
     * whole (a conjunct, a base and its marks, a required ligature) stays one, and kerning stays.
     */
    const litryn_u64 optional = UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_LIGA |
                                UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_CLIG |
                                UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_DLIG;
    const litryn_typesetting_key key = {
        .family = {.length = font->family_length},
        .weight = font->weight == 700 ? LITRYN_TYPOGRAPHY_BOLD : LITRYN_TYPOGRAPHY_NORMAL_WEIGHT,
        .style = font->italic ? LITRYN_TYPOGRAPHY_ITALIC : LITRYN_TYPOGRAPHY_NORMAL_STYLE,
        .features_off = it->letter_spacing ? optional : 0};
    if (r == LITRYN_OK && single)
    {
        const litryn_typesetting_font_request request = {.key = key,
                                                         .family = font->family,
                                                         .utf8 = utf8,
                                                         .logical_length = length,
                                                         .display_scalars = scalars.data,
                                                         .domain = LITRYN_TYPESETTING_DISPLAY,
                                                         .scalar_count = scalars.length};
        r = litryn_font_opentype_resolve(s->fonts, &request, face);
    }
    bool accepted = single && face->found;
    for (size_t k = 0; r == LITRYN_OK && accepted && k < count; ++k)
    {
        const size_t from = breaks[k], to = k + 1 < count ? breaks[k + 1] : length;
        REQUIRE(from < to && to <= length && (k || !from));
        const size_t was = shaped->glyphs.length;
        litryn_typesetting_harfbuzz_context hb = {.allocator = s->allocator};
        const litryn_typesetting_shape_request request = {.utf8 = utf8 + from,
                                                          .domain = LITRYN_TYPESETTING_DISPLAY,
                                                          .logical_length = to - from,
                                                          .context_length = to - from,
                                                          .beginning = true,
                                                          .ending = true,
                                                          .key = key,
                                                          .family = font->family,
                                                          .face = face->face,
                                                          .font_token = face->token,
                                                          .direction = LITRYN_TYPESETTING_LTR,
                                                          .script = script};
        r = litryn_typesetting_harfbuzz_shape(&hb, &request, run_emit, shaped, &accepted);
        litryn_typesetting_shaper_glyph *glyphs = shaped->glyphs.data;
        for (size_t g = was; r == LITRYN_OK && g < shaped->glyphs.length; ++g)
        {
            glyphs[g].cluster_start += from;
        }
    }
    *set = single && face->found && accepted && shaped->upem && shaped->upem <= UINT32_MAX / 2;
    if (r == LITRYN_OK && *set && !s->faces)
    {
        const litryn_font_resources *resources = litryn_font_opentype_resources(s->fonts);
        const litryn_text_display_view faces = {.resources = resources,
                                                .resource_namespace =
                                                    litryn_font_resources_namespace(resources)};
        r = litryn_text_svg_outlines_open(s->allocator, &faces, &s->faces);
    }
    litryn_vector_destroy(&codepoints);
    litryn_vector_destroy(&scalars);
    return r;
}

/* A glyph's outline (`outline`, scratch) through the map that sets it at `size` in user units
 * from its origin (x, y), widened by widen[0] / widen[1] (NULL or zero: not), turned by `axes`
 * (NULL upright), appended to `kept`. */
static litryn_result svg_glyph(paint_stream *t, litryn_u64 face, litryn_u32 glyph, int64_t size,
                               litryn_u32 upem, const litryn_u64 *widen, const int64_t *axes,
                               int64_t x, int64_t y, litryn_vector *outline, litryn_vector *kept)
{
    const bool wide = widen && widen[1];
    static const size_t points[] = {1, 1, 2, 3, 0};
    TRY(charge(t->s, 1));
    outline->length = 0;
    TRY(litryn_text_svg_glyph_outline(t->s->faces, face, glyph, outline));
    litryn_affine map;
    TRY(litryn_effect_glyph_map(size, upem, wide ? widen[0] : 1, wide ? widen[1] : 1, axes, x, y,
                                &map));
    const litryn_path_segment *p = outline->data;
    for (size_t q = 0; q < outline->length; ++q)
    {
        litryn_path_segment seg = {.verb = p[q].verb};
        REQUIRE((unsigned)seg.verb <= LITRYN_PATH_CLOSE);
        for (size_t c = 0; c < points[seg.verb]; ++c)
        {
            TRY(litryn_affine_apply(&map, p[q].x[c], p[q].y[c], &seg.x[c], &seg.y[c]));
        }
        TRY(litryn_vector_append(kept, &seg, 1));
    }
    return LITRYN_OK;
}

static litryn_result hold_dash(litryn_native_scene *s, const litryn_layout_unit *dash, size_t count,
                               litryn_text_svg_graphic *paint);
static litryn_result svg_gradient(litryn_native_scene *s, const litryn_svg_drawing *d,
                                  const litryn_svg_gradient *g, litryn_text_svg_gradient *out);

/* A run's outlines (`kept`) as one filled record (non-zero) in the drawing's user units, in the
 * run's colour, inside the drawing's scopes, kept for the scene's life
 * (litryn_native_scene.outlines); nothing for none. */
static litryn_result svg_record(paint_stream *t, const litryn_svg_drawing *d,
                                const litryn_svg_item *it, litryn_vector *kept, size_t source,
                                bool k100)
{
    litryn_native_scene *s = t->s;
    litryn_text_svg_graphic paint = {.source = source,
                                     .page = t->page,
                                     .before_line = t->before,
                                     .path = kept->data,
                                     .path_count = kept->length};
    int64_t extent[4];
    if (!kept->length || !litryn_path_bounds(kept->data, kept->length, extent))
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_reserve(&s->outlines, s->outlines.length + 1));
    TRY(litryn_vector_append(&s->outlines, kept, 1)); /* Reserved: it owns the segments now. */
    *kept = (litryn_vector){0};
    paint.right = extent[2];
    paint.bottom = extent[3];
    for (size_t c = 0; c < 3; ++c)
    {
        paint.rgb[c] = it->rgb[c];
    }
    if (k100 && !it->gradient.count && !it->rgb[0] && !it->rgb[1] && !it->rgb[2])
    {
        paint.ink = (litryn_ink){.space = LITRYN_INK_CMYK, .value = {0, 0, 0, LITRYN_INK_ONE}};
    }
    /* A gradient fill, its geometry in user units as a shape's (paint_drawing_items). */
    TRY(svg_gradient(s, d, &it->gradient, &paint.gradient));
    if (!it->stroked)
    {
        return it->unfilled ? LITRYN_OK : stream_add(t, &paint);
    }
    /* Stroked: filled (unless unfilled), then stroked as a shape is, each at its own opacity. */
    for (unsigned pass = it->unfilled ? 1u : 0u; pass < 2; ++pass)
    {
        const int64_t opacity = pass ? it->stroke_opacity : it->fill_opacity;
        const litryn_text_svg_scope scope = {.matrix = litryn_affine_identity(),
                                             .opacity = opacity};
        const bool scoped = opacity < LITRYN_AFFINE_ONE;
        litryn_text_svg_graphic g = paint;
        if (pass)
        {
            g.outlined = true;
            g.stroke = it->width;
            g.cap = it->cap;
            g.join = it->join;
            g.miter = it->miter;
            TRY(hold_dash(s, it->dash_count ? d->dashes + it->dash_first : NULL, it->dash_count,
                          &g));
            for (size_t c = 0; c < 3; ++c)
            {
                g.rgb[c] = it->stroke_rgb[c];
            }
            g.gradient = (litryn_text_svg_gradient){0};
            g.ink = (litryn_ink){0};
            if (k100 && !it->stroke_rgb[0] && !it->stroke_rgb[1] && !it->stroke_rgb[2])
            {
                g.ink = (litryn_ink){.space = LITRYN_INK_CMYK, .value = {0, 0, 0, LITRYN_INK_ONE}};
            }
        }
        TRY(scoped ? stream_op(t, LITRYN_TEXT_SVG_OPEN, &scope) : LITRYN_OK);
        TRY(stream_add(t, &g));
        TRY(scoped ? stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL) : LITRYN_OK);
    }
    return LITRYN_OK;
}

/* A placed SVG's run of text standing at its own x and y: shaped whole (svg_shape);
 * each glyph's outline through the map that sets it at the run's size (font-size in user units)
 * from its anchor, its pen position the exact sum of the advances before it, rounded once. The
 * outlines are one record (svg_record), so the screen and the PDF paint the same. A run the face
 * cannot set refuses at the image (3115), never drawn with another glyph or dropped. */
static litryn_result svg_run(paint_stream *t, const litryn_svg_drawing *d,
                             const litryn_svg_item *it, size_t source, bool k100,
                             litryn_authored_origin at)
{
    litryn_native_scene *s = t->s;
    if (!s->fonts)
    {
        return effect_refused(t, at, LITRYN_PUBLISHING_HINT_SVG_TEXT);
    }
    litryn_vector kept, outline;
    run_glyphs shaped = {0};
    TRY(litryn_vector_init(&kept, s->allocator, sizeof(litryn_path_segment),
                           _Alignof(litryn_path_segment)));
    litryn_result r = litryn_vector_init(&outline, s->allocator, sizeof(litryn_path_segment),
                                         _Alignof(litryn_path_segment));
    r = r == LITRYN_OK ? litryn_vector_init(&shaped.glyphs, s->allocator,
                                            sizeof(litryn_typesetting_shaper_glyph),
                                            _Alignof(litryn_typesetting_shaper_glyph))
                       : r;
    litryn_typesetting_font face = {0};
    bool set = false;
    const size_t whole = 0;
    r = r == LITRYN_OK ? svg_shape(t, d, it, &whole, 1, &shaped, &face, &set) : r;
    /* The run's whole advance, which its anchor takes a part of, and each glyph's pen. */
    const litryn_typesetting_shaper_glyph *glyphs = shaped.glyphs.data;
    int64_t total = 0;
    for (size_t k = 0; r == LITRYN_OK && set && k < shaped.glyphs.length; ++k)
    {
        const int64_t a = glyphs[k].x_advance;
        r = (a >= 0 && total <= INT64_MAX / 8 - a) || (a < 0 && total >= INT64_MIN / 8 - a)
                ? LITRYN_OK
                : LITRYN_ERROR_LIMIT;
        total += r == LITRYN_OK ? a : 0;
    }
    int64_t pen[2] = {0, 0};
    for (size_t k = 0; r == LITRYN_OK && set && k < shaped.glyphs.length; ++k)
    {
        const litryn_typesetting_shaper_glyph *g = &glyphs[k];
        const int64_t bound = INT64_MAX / 16;
        r = g->glyph <= UINT32_MAX && g->x_offset > -bound && g->x_offset < bound &&
                    g->y_offset > -bound && g->y_offset < bound && g->y_advance > -bound &&
                    g->y_advance < bound && pen[1] > -bound && pen[1] < bound
                ? r
                : LITRYN_ERROR_LIMIT;
        /* Its origin: the anchor, less the part of the whole advance its text-anchor takes (none,
         * half or all), plus its pen and offset; y up in the face, down in user units. */
        int64_t dx = 0;
        int64_t dy = 0;
        r = r == LITRYN_OK ? litryn_layout_scale_design(2 * (pen[0] + g->x_offset) -
                                                            (int64_t)it->anchor * total,
                                                        it->size, 2 * shaped.upem, &dx)
                           : r;
        r = r == LITRYN_OK
                ? litryn_layout_scale_design(pen[1] + g->y_offset, it->size, shaped.upem, &dy)
                : r;
        r = r == LITRYN_OK &&
                    ((dx >= 0 && it->x <= INT64_MAX - dx) || (dx < 0 && it->x >= INT64_MIN - dx)) &&
                    ((dy <= 0 && it->y <= INT64_MAX + dy) || (dy > 0 && it->y >= INT64_MIN + dy))
                ? svg_glyph(t, face.face.value, (litryn_u32)g->glyph, it->size, shaped.upem, NULL,
                            NULL, it->x + dx, it->y - dy, &outline, &kept)
            : r == LITRYN_OK ? LITRYN_ERROR_LIMIT
                             : r;
        pen[0] += g->x_advance;
        pen[1] += g->y_advance;
    }
    r = r == LITRYN_OK && !set ? effect_refused(t, at, LITRYN_PUBLISHING_HINT_SVG_TEXT) : r;
    r = r == LITRYN_OK ? svg_record(t, d, it, &kept, source, k100) : r;
    litryn_vector_destroy(&kept);
    litryn_vector_destroy(&outline);
    litryn_vector_destroy(&shaped.glyphs);
    return r;
}

/* The scalar whose UTF-8 starts at utf8[b] (valid: the reader keeps UTF-8). */
static litryn_u32 utf8_scalar_at(const unsigned char *utf8, size_t b)
{
    const unsigned char lead = utf8[b];
    if (lead < 0x80u)
    {
        return lead;
    }
    const size_t length = lead < 0xE0u ? 2 : lead < 0xF0u ? 3 : 4;
    litryn_u32 v = lead & (0x7Fu >> length);
    for (size_t k = 1; k < length; ++k)
    {
        v = v << 6 | (utf8[b + k] & 0x3Fu);
    }
    return v;
}

/* Whether a character inside a cluster stands apart from the cluster's first (`base`): it has an
 * x or y of its own, a dx or dy that moves it, or another turn. */
static bool svg_place_apart(const litryn_svg_place *base, const litryn_svg_place *p)
{
    const bool turn =
        (base->set & 16u) != (p->set & 16u) ||
        ((p->set & 16u) && (base->turn[0] != p->turn[0] || base->turn[1] != p->turn[1]));
    return (p->set & 3u) || ((p->set & 4u) && p->dx) || ((p->set & 8u) && p->dy) || turn;
}

/* A positioned text's glyph (svg_text): its run's item, its face and glyph, where its origin
 * stands in user units once its chunk is anchored, and its turn (rotate), if any. On a textPath
 * (`path`, one past its index in the drawing's paths) those are along and across the path until
 * svg_on_path sets the glyph on it, `at` its cluster's place and `mid` its cluster's advance
 * midpoint along the path; `after`, a glyph of a run after a textPath and in its chunk, that
 * path's; `hidden`, a glyph off its open path; `bent_count` segments from `bent_first` of the
 * layout's `bent`, a glyph bent along its path (method="stretch"), else none. */
typedef struct svg_placed
{
    size_t item;
    litryn_u64 face;
    litryn_u32 glyph, upem;
    int64_t size, x, y;
    bool turned, hidden;
    int64_t axes[4];
    size_t path, after, bent_first, bent_count;
    int64_t at[2], mid;
    /* The least and greatest x its advance reaches, its cluster's number in the text, and its
     * horizontal scale (lengthAdjust="spacingAndGlyphs"), numerator and denominator; zero 1/1. */
    int64_t reach[2];
    size_t cluster;
    litryn_u64 widen[2];
    /* Its x advance in design units, and for a glyph bent along its path (`celled`) the bounds
     * of its glyph cell bent with it, user units (svg_text_box). */
    int64_t advance, cell[4];
    bool celled;
    /* Its x offset from its pen position in design units, and the letter- and word-spacing after
     * it in user units (svg_spaced): what a decoration spans (svg_decoration). */
    int64_t offset, spacing;
    /* Whether its run's script is Han, Hiragana, Katakana, Bopomofo or Hangul, where a
     * decoration skips no ink under text-decoration-skip-ink: auto (svg_band_keep). */
    bool cjk;
    /* A bent glyph's line x that stands at the path's start (its cluster's midpoint less how far
     * along the path it stands), at user units times 2^scale (svg_bend). */
    int64_t bend_left;
} svg_placed;

/* A placed SVG's positioned texts as svg_text lays them out: their glyphs (svg_placed), the
 * outlines of those bent along a path, and the scope's maps from user units onto the page, the
 * innermost last, which give a path the scale it is flattened at (svg_scale). */
typedef struct svg_layout
{
    litryn_vector placed, bent, maps, chunks;
    /* The text's bounding box, the union of its glyph cells (svg_text_box), user units, for a
     * text one of whose runs is filled with a box gradient (`boxed`). */
    int64_t box[4];
    bool boxed;
    bool want_box; /* The box asked for whatever the runs' paint (a decoration's box gradient). */
    int scale;     /* The text's paths at user units times 2^scale (svg_on_path). */
} svg_layout;

/* A text chunk of a positioned text (SVG 2 §11.10.2): its glyphs from `first`, the x of its first
 * character and the text-anchor of its first character's run. */
typedef struct svg_chunk
{
    size_t first;
    int64_t start;
    unsigned char anchor;
} svg_chunk;

/* A glyph's places along x moved by `shift`. */
static litryn_result svg_glyph_shift(svg_placed *g, int64_t shift)
{
    int64_t *moved[5] = {&g->x, &g->at[0], &g->mid, &g->reach[0], &g->reach[1]};
    for (size_t m = 0; m < 5; ++m)
    {
        if ((shift >= 0 && *moved[m] > INT64_MAX - shift) ||
            (shift < 0 && *moved[m] < INT64_MIN - shift))
        {
            return LITRYN_ERROR_LIMIT;
        }
        *moved[m] += shift;
    }
    return LITRYN_OK;
}

/* A chunk's glyphs [c->first, end) moved by its anchor (SVG 2 §11.5.2 "Apply anchoring") over the
 * least and greatest x its glyphs' advances reach: start, its least x at its start; middle, their
 * mean (floored); end, its greatest. */
static litryn_result svg_chunk_shift(svg_placed *placed, size_t end, const svg_chunk *c)
{
    if (c->first >= end)
    {
        return LITRYN_OK;
    }
    int64_t low = INT64_MAX, high = INT64_MIN;
    for (size_t k = c->first; k < end; ++k)
    {
        for (size_t m = 0; m < 2; ++m)
        {
            low = placed[k].reach[m] < low ? placed[k].reach[m] : low;
            high = placed[k].reach[m] > high ? placed[k].reach[m] : high;
        }
    }
    int64_t reach = low;
    if (c->anchor == 1)
    {
        const int64_t odd = low % 2 + high % 2;
        reach = low / 2 + high / 2 + (odd >= 0 ? odd / 2 : (odd - 1) / 2);
    }
    else if (c->anchor == 2)
    {
        reach = high;
    }
    if ((reach < 0 && c->start > INT64_MAX + reach) || (reach > 0 && c->start < INT64_MIN + reach))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const int64_t shift = c->start - reach;
    for (size_t k = c->first; k < end; ++k)
    {
        TRY(svg_glyph_shift(&placed[k], shift));
    }
    return LITRYN_OK;
}

/* A positioned text (litryn_svg_item.place_count, SVG 2 §11.5 and §11.10): its runs from item
 * `first` (its `start`) to the next text's, laid out together into `placed` (svg_placed), each run
 * at its own item. The current text position starts at (0, 0); each cluster's first character's
 * place sets it (x, y: a new chunk) and moves it (dx, dy), and its glyphs stand from there, each
 * at the exact sum of the advances since the last character placed, rounded once, the position
 * moving on by the advances; a character inside a cluster standing apart from its first
 * (svg_place_apart: a ligature's second letter given x) is shaped apart from those before it, as
 * browsers do, and a mark's own place is not read: it stands with its base. Rotate turns each glyph
 * about its origin by its cluster's first character's angle. Each chunk is then moved by its
 * text-anchor about its first character's place after its dx. A run the face cannot set refuses at
 * the image (3115). */
/* The spacing after a cluster whose characters start at `chars` (`left` bytes to its run's end):
 * its run's letter-spacing, and its word-spacing too after a space or no-break space (CSS Text 3
 * §8), added to *x (the line's origin, so every place after it moves) and to the reach of the run's
 * last glyph placed (item `k`), so a chunk's anchor counts it, as browsers count it. */
static litryn_result svg_spaced(litryn_vector *placed, size_t k, const litryn_svg_item *it,
                                const unsigned char *chars, size_t left, int64_t *x)
{
    const bool space = chars[0] == ' ' || (left > 1 && chars[0] == 0xC2u && chars[1] == 0xA0u);
    const int64_t gap = it->letter_spacing, word = space ? it->word_spacing : 0;
    const int64_t bound = INT64_MAX / 8;
    if (gap <= -bound || gap >= bound || word <= -bound || word >= bound || *x <= -bound ||
        *x >= bound)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *x += gap + word;
    svg_placed *last = placed->length ? (svg_placed *)placed->data + placed->length - 1 : NULL;
    if (last && last->item == k && last->reach[1] > -bound && last->reach[1] < bound)
    {
        last->reach[1] += gap + word;
        last->spacing += gap + word;
    }
    return LITRYN_OK;
}

static litryn_result svg_on_path(paint_stream *t, const litryn_svg_drawing *d, svg_layout *layout,
                                 int scale, bool *refused);
static litryn_result svg_fit(const litryn_svg_drawing *d, svg_layout *layout);

/* A placed glyph's cell (SVG 2 §8.10's glyph cell): its advance wide from its origin, from its
 * face's ascent above its baseline to its descent below, its four corners set through the map its
 * outline is set through (turned, widened, at its place), user units, in the order a rectangle's
 * outline takes them. */
static litryn_result svg_cell_corners(paint_stream *t, const svg_placed *g, int64_t out[4][2])
{
    litryn_typesetting_face_metrics m;
    TRY(litryn_font_opentype_face_metrics(t->s->fonts, (litryn_typesetting_face){.value = g->face},
                                          &m));
    const int64_t bound = INT64_C(1) << 30;
    if (g->advance <= -bound || g->advance >= bound || m.ascent >= bound || m.descent >= bound)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const bool wide = g->widen[1] != 0;
    litryn_affine map;
    TRY(litryn_effect_glyph_map(g->size, g->upem, wide ? g->widen[0] : 1, wide ? g->widen[1] : 1,
                                g->turned ? g->axes : NULL, g->x, g->y, &map));
    /* Design units, y up, Q31.32. */
    const int64_t xs[4] = {0, g->advance, g->advance, 0};
    const int64_t ys[4] = {m.ascent, m.ascent, -m.descent, -m.descent};
    for (size_t k = 0; k < 4; ++k)
    {
        TRY(litryn_affine_apply(&map, xs[k] * (INT64_C(1) << 32), ys[k] * (INT64_C(1) << 32),
                                &out[k][0], &out[k][1]));
    }
    return LITRYN_OK;
}

/* The bounding box of a positioned text (SVG 2 §8.10, "the union of the glyph cells"): each glyph
 * not hidden its cell (svg_cell_corners), a glyph bent along its path its cell bent with it
 * (`celled`); none for a text without a glyph shown. Into layout->box, layout->boxed false for
 * none. */
static litryn_result svg_text_box(paint_stream *t, svg_layout *layout)
{
    const svg_placed *p = layout->placed.data;
    int64_t box[4] = {INT64_MAX, INT64_MAX, INT64_MIN, INT64_MIN};
    for (size_t k = 0; k < layout->placed.length; ++k)
    {
        const svg_placed *g = &p[k];
        if (g->hidden)
        {
            continue;
        }
        int64_t corner[4][2] = {{g->cell[0], g->cell[1]},
                                {g->cell[2], g->cell[1]},
                                {g->cell[2], g->cell[3]},
                                {g->cell[0], g->cell[3]}};
        if (!g->celled)
        {
            TRY(svg_cell_corners(t, g, corner));
        }
        for (size_t c = 0; c < 4; ++c)
        {
            box[0] = corner[c][0] < box[0] ? corner[c][0] : box[0];
            box[1] = corner[c][1] < box[1] ? corner[c][1] : box[1];
            box[2] = corner[c][0] > box[2] ? corner[c][0] : box[2];
            box[3] = corner[c][1] > box[3] ? corner[c][1] : box[3];
        }
    }
    layout->boxed = box[0] <= box[2];
    memcpy(layout->box, box, sizeof(box));
    return LITRYN_OK;
}

static litryn_result svg_text(paint_stream *t, const litryn_svg_drawing *d, size_t first,
                              svg_layout *layout, int scale, litryn_authored_origin at,
                              bool *refused)
{
    litryn_native_scene *s = t->s;
    litryn_vector *placed = &layout->placed;
    placed->length = 0;
    layout->bent.length = 0;
    size_t before = 0, after = 0; /* The run before's path; the path a chunk goes on after. */
    *refused = false;
    litryn_vector breaks, index_of = {0}, starts = {0};
    run_glyphs shaped = {0};
    TRY(litryn_vector_init(&breaks, s->allocator, sizeof(size_t), _Alignof(size_t)));
    litryn_result r =
        litryn_vector_init(&shaped.glyphs, s->allocator, sizeof(litryn_typesetting_shaper_glyph),
                           _Alignof(litryn_typesetting_shaper_glyph));
    r = r == LITRYN_OK
            ? litryn_vector_init(&index_of, s->allocator, sizeof(size_t), _Alignof(size_t))
            : r;
    r = r == LITRYN_OK ? litryn_vector_init(&starts, s->allocator, sizeof(bool), _Alignof(bool))
                       : r;
    int64_t cur[2] = {0, 0}; /* The current text position, user units. */
    svg_chunk chunk = {0};
    bool fresh = true; /* No glyph of the chunk placed yet. */
    size_t clusters = 0;
    bool boxed = layout->want_box; /* Its box is needed (svg_text_box). */
    layout->chunks.length = 0;
    for (size_t k = first; r == LITRYN_OK && k < d->item_count; ++k)
    {
        const litryn_svg_item *it = &d->items[k];
        if (it->kind != LITRYN_SVG_TEXT_RUN)
        {
            continue;
        }
        if (k > first && (it->start || !it->place_count))
        {
            break;
        }
        REQUIRE(it->place_first <= d->place_count &&
                it->place_count <= d->place_count - it->place_first && it->path <= d->path_count &&
                it->box_gradient <= d->gradient_count);
        boxed |= it->box_gradient != 0;
        after = !it->path && before ? before : after;
        before = it->path;
        const litryn_svg_place *places = d->places + it->place_first;
        const unsigned char *utf8 = (const unsigned char *)d->text + it->text_first;
        /* Each character's first byte, and its scalar index by byte. */
        size_t scalars = 0;
        index_of.length = 0;
        for (size_t b = 0; r == LITRYN_OK && b < it->text_length; ++b)
        {
            r = litryn_vector_append(&index_of, &scalars, 1);
            scalars += (utf8[b] & 0xC0u) != 0x80u;
        }
        if (r != LITRYN_OK)
        {
            break;
        }
        REQUIRE(scalars == it->place_count);
        const size_t *index_at = index_of.data; /* A byte's character. */
        /* Where its grapheme clusters start: letter-spacing goes between them (CSS Text 3 §8). */
        starts.length = 0;
        r = litryn_vector_reserve(&starts, it->text_length);
        starts.length = r == LITRYN_OK ? it->text_length : 0;
        r = r == LITRYN_OK ? litryn_typesetting_grapheme_starts(utf8, it->text_length, starts.data)
                           : r;
        if (r != LITRYN_OK)
        {
            break;
        }
        const bool *grapheme = starts.data;
        /* Shaped whole, then again in pieces where a cluster holds a character, not a mark, with
         * a place of its own past its first. */
        litryn_typesetting_font face = {0};
        bool set = false;
        breaks.length = 0;
        const size_t zero = 0;
        r = litryn_vector_append(&breaks, &zero, 1);
        shaped.glyphs.length = 0;
        r = r == LITRYN_OK ? svg_shape(t, d, it, &zero, 1, &shaped, &face, &set) : r;
        for (int pass = 0; r == LITRYN_OK && set && pass < 2; ++pass)
        {
            const litryn_typesetting_shaper_glyph *g = shaped.glyphs.data;
            bool split = false;
            for (size_t q = 0; r == LITRYN_OK && q < shaped.glyphs.length; ++q)
            {
                const size_t from = g[q].cluster_start;
                size_t to = it->text_length;
                for (size_t n = q + 1; n < shaped.glyphs.length; ++n)
                {
                    if (g[n].cluster_start != from)
                    {
                        to = g[n].cluster_start;
                        break;
                    }
                }
                size_t index = index_at[from];
                for (size_t b = from; b < to; ++b)
                {
                    if ((utf8[b] & 0xC0u) == 0x80u)
                    {
                        continue;
                    }
                    if (b > from && svg_place_apart(&places[index_at[from]], &places[index]) &&
                        !litryn_typesetting_harfbuzz_mark(utf8_scalar_at(utf8, b)))
                    {
                        const size_t *have = breaks.data;
                        bool known = false;
                        for (size_t m = 0; m < breaks.length; ++m)
                        {
                            known |= have[m] == b;
                        }
                        r = known ? r : litryn_vector_append(&breaks, &b, 1);
                        split |= !known;
                    }
                    ++index;
                }
            }
            if (!split || pass)
            {
                break;
            }
            size_t *have = breaks.data;
            for (size_t m = 1; m < breaks.length; ++m)
            {
                for (size_t n = m; n > 0 && have[n - 1] > have[n]; --n)
                {
                    const size_t swap = have[n];
                    have[n] = have[n - 1];
                    have[n - 1] = swap;
                }
            }
            shaped.glyphs.length = 0;
            r = svg_shape(t, d, it, breaks.data, breaks.length, &shaped, &face, &set);
        }
        if (r == LITRYN_OK && !set)
        {
            *refused = true;
            break;
        }
        /* Place each glyph. */
        const litryn_typesetting_shaper_glyph *g = shaped.glyphs.data;
        static const char cjk_scripts[5][4] = {{'H', 'a', 'n', 'i'},
                                               {'H', 'i', 'r', 'a'},
                                               {'K', 'a', 'n', 'a'},
                                               {'B', 'o', 'p', 'o'},
                                               {'H', 'a', 'n', 'g'}};
        bool cjk = false;
        for (size_t c = 0; c < 5; ++c)
        {
            cjk |= !memcmp(shaped.script.tag, cjk_scripts[c], 4);
        }
        int64_t origin[2] = {cur[0], cur[1]}; /* Where the pen counts from. */
        int64_t pen[2] = {0, 0};
        size_t cluster = SIZE_MAX;
        bool turned = false;
        int64_t axes[4] = {0}, place_at[2] = {0, 0}, place_mid = 0;
        for (size_t q = 0; r == LITRYN_OK && q < shaped.glyphs.length; ++q)
        {
            const int64_t bound = INT64_MAX / 16;
            r = g[q].glyph <= UINT32_MAX && g[q].x_offset > -bound && g[q].x_offset < bound &&
                        g[q].y_offset > -bound && g[q].y_offset < bound &&
                        g[q].x_advance > -bound && g[q].x_advance < bound &&
                        g[q].y_advance > -bound && g[q].y_advance < bound && pen[0] > -bound &&
                        pen[0] < bound && pen[1] > -bound && pen[1] < bound
                    ? r
                    : LITRYN_ERROR_LIMIT;
            if (r == LITRYN_OK && g[q].cluster_start != cluster)
            {
                /* letter-spacing after the cluster before where a grapheme cluster ends there
                 * (not after a half form inside a conjunct), word-spacing too after a space. */
                r = cluster == SIZE_MAX || !grapheme[g[q].cluster_start]
                        ? r
                        : svg_spaced(placed, k, it, utf8 + cluster, it->text_length - cluster,
                                     &origin[0]);
                cluster = g[q].cluster_start;
                REQUIRE(cluster < it->text_length);
                const litryn_svg_place *p = &places[index_at[cluster]];
                int64_t moved[2];
                r = litryn_layout_scale_design(pen[0], it->size, shaped.upem, &moved[0]);
                r = r == LITRYN_OK
                        ? litryn_layout_scale_design(pen[1], it->size, shaped.upem, &moved[1])
                        : r;
                if (r == LITRYN_OK && (p->set & 15u))
                {
                    /* The position so far, then this character's own. */
                    cur[0] = origin[0] + moved[0];
                    cur[1] = origin[1] - moved[1];
                    if (p->set & 3u)
                    {
                        after = 0;
                        if (placed->length)
                        {
                            r = litryn_vector_append(&layout->chunks, &chunk, 1);
                        }
                        chunk = (svg_chunk){.first = placed->length, .anchor = it->anchor};
                        fresh = true;
                    }
                    cur[0] = p->set & 1u ? p->x : cur[0];
                    cur[1] = p->set & 2u ? p->y : cur[1];
                    cur[0] += p->set & 4u ? p->dx : 0;
                    cur[1] += p->set & 8u ? p->dy : 0;
                    /* A chunk is anchored at its first character's place, after its dx. */
                    chunk.start = p->set & 3u ? cur[0] : chunk.start;
                    origin[0] = cur[0];
                    origin[1] = cur[1];
                    pen[0] = pen[1] = 0;
                }
                if (r == LITRYN_OK && placed->length == chunk.first && fresh && !(p->set & 3u))
                {
                    /* The text's first chunk starts where its first character stands. */
                    chunk.start = origin[0];
                    chunk.anchor = it->anchor;
                }
                turned = (p->set & 16u) != 0;
                if (turned)
                {
                    axes[0] = p->turn[0];
                    axes[1] = p->turn[1];
                    axes[2] = -p->turn[1];
                    axes[3] = p->turn[0];
                }
                /* The cluster's place and its advance's midpoint (a textPath's glyphs stand by
                 * it), half its advance truncated toward zero. */
                int64_t advance = 0, from = 0, to = 0, down = 0;
                for (size_t n = q; n < shaped.glyphs.length && g[n].cluster_start == cluster; ++n)
                {
                    r = g[n].x_advance > -bound && g[n].x_advance < bound && advance > -bound &&
                                advance < bound
                            ? r
                            : LITRYN_ERROR_LIMIT;
                    advance += r == LITRYN_OK ? g[n].x_advance : 0;
                }
                r = r == LITRYN_OK
                        ? litryn_layout_scale_design(pen[0], it->size, shaped.upem, &from)
                        : r;
                r = r == LITRYN_OK
                        ? litryn_layout_scale_design(pen[0] + advance, it->size, shaped.upem, &to)
                        : r;
                r = r == LITRYN_OK
                        ? litryn_layout_scale_design(pen[1], it->size, shaped.upem, &down)
                        : r;
                place_at[0] = origin[0] + from;
                place_at[1] = origin[1] - down;
                place_mid = place_at[0] + (to - from) / 2;
                ++clusters;
            }
            int64_t dx = 0, dy = 0, ahead = 0;
            r = r == LITRYN_OK
                    ? litryn_layout_scale_design(pen[0] + g[q].x_offset, it->size, shaped.upem, &dx)
                    : r;
            r = r == LITRYN_OK
                    ? litryn_layout_scale_design(pen[1] + g[q].y_offset, it->size, shaped.upem, &dy)
                    : r;
            r = r == LITRYN_OK ? litryn_layout_scale_design(pen[0] + g[q].x_advance, it->size,
                                                            shaped.upem, &ahead)
                               : r;
            if (r != LITRYN_OK)
            {
                break;
            }
            int64_t here = 0;
            r = litryn_layout_scale_design(pen[0], it->size, shaped.upem, &here);
            const int64_t left = origin[0] + here, right = origin[0] + ahead;
            fresh = false;
            const svg_placed glyph = {.item = k,
                                      .face = face.face.value,
                                      .glyph = (litryn_u32)g[q].glyph,
                                      .upem = shaped.upem,
                                      .size = it->size,
                                      .x = origin[0] + dx,
                                      .y = origin[1] - dy,
                                      .turned = turned,
                                      .axes = {axes[0], axes[1], axes[2], axes[3]},
                                      .path = it->path,
                                      .after = it->path ? 0 : after,
                                      .at = {place_at[0], place_at[1]},
                                      .mid = place_mid,
                                      .reach = {left, right},
                                      .cluster = clusters,
                                      .advance = g[q].x_advance,
                                      .offset = g[q].x_offset,
                                      .cjk = cjk};
            r = r == LITRYN_OK ? litryn_vector_append(placed, &glyph, 1) : r;
            pen[0] += g[q].x_advance;
            pen[1] += g[q].y_advance;
        }
        /* The position after the run, after its last cluster's spacing. */
        r = r == LITRYN_OK && cluster != SIZE_MAX
                ? svg_spaced(placed, k, it, utf8 + cluster, it->text_length - cluster, &origin[0])
                : r;
        int64_t moved[2] = {0, 0};
        r = r == LITRYN_OK ? litryn_layout_scale_design(pen[0], it->size, shaped.upem, &moved[0])
                           : r;
        r = r == LITRYN_OK ? litryn_layout_scale_design(pen[1], it->size, shaped.upem, &moved[1])
                           : r;
        cur[0] = origin[0] + moved[0];
        cur[1] = origin[1] - moved[1];
    }
    /* textLength, then each chunk anchored (SVG 2 §11.5.2's order). */
    r = r == LITRYN_OK && !*refused ? litryn_vector_append(&layout->chunks, &chunk, 1) : r;
    r = r == LITRYN_OK && !*refused && d->fit_count ? svg_fit(d, layout) : r;
    const svg_chunk *chunks = layout->chunks.data;
    for (size_t c = 0; r == LITRYN_OK && !*refused && c < layout->chunks.length; ++c)
    {
        const size_t end = c + 1 < layout->chunks.length ? chunks[c + 1].first : placed->length;
        r = svg_chunk_shift(placed->data, end, &chunks[c]);
    }
    layout->boxed = boxed; /* Asked: svg_on_path bends the cells too. */
    layout->scale = scale;
    r = r == LITRYN_OK && !*refused && d->path_count ? svg_on_path(t, d, layout, scale, refused)
                                                     : r;
    r = r == LITRYN_OK && !*refused && boxed ? svg_text_box(t, layout) : r;
    if (*refused)
    {
        placed->length = 0; /* None of a text one of whose runs is refused is drawn. */
    }
    r = r == LITRYN_OK && *refused ? effect_refused(t, at, LITRYN_PUBLISHING_HINT_SVG_TEXT) : r;
    litryn_vector_destroy(&starts);
    litryn_vector_destroy(&index_of);
    litryn_vector_destroy(&shaped.glyphs);
    litryn_vector_destroy(&breaks);
    return r;
}

/* The fit at `level` (litryn_svg_item.fit) of a placed glyph's run, and the fit of a deeper level
 * it is in (a resolved descendant at that level, SVG 2 §11.5.2), zero for none. */
static size_t fit_of(const litryn_svg_drawing *d, const svg_placed *g, size_t level, size_t *deeper)
{
    const litryn_svg_item *it = &d->items[g->item];
    *deeper = 0;
    for (size_t l = level + 1; l < 3 && !*deeper; ++l)
    {
        *deeper = it->fit[l];
    }
    return it->fit[level];
}

/* textLength (SVG 2 §11.5.2 "Apply 'textLength' attribute"), its innermost elements first: for
 * each element with one, over its glyphs, a and b the least and greatest x their advances reach and
 * delta the length less b - a. lengthAdjust="spacing": its units (its clusters, a descendant with a
 * textLength of its own counting as one, as SVG says it is treated) after the first each move by
 * delta / (units - 1) more than the one before, truncated, its last by delta exactly; characters
 * after it are not moved, as SVG has it. "spacingAndGlyphs": each x from a scaled about a by
 * length / (b - a), and each glyph widened by that ratio. Before chunks are anchored. */
static litryn_result svg_fit(const litryn_svg_drawing *d, svg_layout *layout)
{
    svg_placed *p = layout->placed.data;
    const size_t n = layout->placed.length;
    for (size_t level = 3; level-- > 0;)
    {
        for (size_t i = 0; i < n;)
        {
            size_t deeper = 0;
            const size_t fit = fit_of(d, &p[i], level, &deeper);
            size_t j = i + 1;
            while (j < n && fit_of(d, &p[j], level, &deeper) == fit)
            {
                ++j;
            }
            if (!fit)
            {
                i = j;
                continue;
            }
            REQUIRE(fit <= d->fit_count);
            const litryn_svg_fit *f = &d->fits[fit - 1];
            int64_t a = INT64_MAX, b = INT64_MIN;
            size_t units = 0, last_key = SIZE_MAX, last_deeper = SIZE_MAX;
            for (size_t k = i; k < j; ++k)
            {
                for (size_t m = 0; m < 2; ++m)
                {
                    a = p[k].reach[m] < a ? p[k].reach[m] : a;
                    b = p[k].reach[m] > b ? p[k].reach[m] : b;
                }
                (void)fit_of(d, &p[k], level, &deeper);
                const size_t key = deeper ? deeper : p[k].cluster;
                units += key != last_key || (deeper != 0) != (last_deeper != 0);
                last_key = key;
                last_deeper = deeper;
            }
            if (b - a > INT64_MAX / 4 || f->length > INT64_MAX / 4)
            {
                return LITRYN_ERROR_LIMIT;
            }
            const int64_t span = b - a, delta = f->length - span;
            if (f->glyphs && span > 0)
            {
                for (size_t k = i; k < j; ++k)
                {
                    int64_t *xs[5] = {&p[k].x, &p[k].at[0], &p[k].mid, &p[k].reach[0],
                                      &p[k].reach[1]};
                    for (size_t m = 0; m < 5; ++m)
                    {
                        const int64_t from = *xs[m] - a;
                        const litryn_u64 magnitude =
                            from < 0 ? 0 - (litryn_u64)from : (litryn_u64)from;
                        litryn_u64 q = 0, rem = 0;
                        TRY(litryn_integer_product_ratio(magnitude, (litryn_u64)f->length,
                                                         (litryn_u64)span, &q, &rem));
                        if (q > (litryn_u64)INT64_MAX / 4)
                        {
                            return LITRYN_ERROR_LIMIT;
                        }
                        *xs[m] = a + (from < 0 ? -(int64_t)q : (int64_t)q);
                    }
                    /* Widened by length / span on top of any inner widening. */
                    litryn_u64 num = p[k].widen[1] ? p[k].widen[0] : 1;
                    litryn_u64 den = p[k].widen[1] ? p[k].widen[1] : 1;
                    litryn_u64 q = 0, rem = 0;
                    TRY(litryn_integer_product_ratio(num, (litryn_u64)f->length, 1, &q, &rem));
                    num = q;
                    TRY(litryn_integer_product_ratio(den, (litryn_u64)span, 1, &q, &rem));
                    den = q;
                    while (num > UINT32_MAX || den > UINT32_MAX)
                    {
                        num = (num + 1) / 2;
                        den = (den + 1) / 2;
                    }
                    p[k].widen[0] = num;
                    p[k].widen[1] = den ? den : 1;
                }
            }
            else if (!f->glyphs && units > 1)
            {
                const int64_t step = delta / (int64_t)(units - 1);
                size_t unit = 0;
                last_key = SIZE_MAX;
                last_deeper = SIZE_MAX;
                for (size_t k = i; k < j; ++k)
                {
                    (void)fit_of(d, &p[k], level, &deeper);
                    const size_t key = deeper ? deeper : p[k].cluster;
                    unit += k > i && (key != last_key || (deeper != 0) != (last_deeper != 0));
                    last_key = key;
                    last_deeper = deeper;
                    TRY(svg_glyph_shift(&p[k], unit + 1 == units ? delta : step * (int64_t)unit));
                }
            }
            i = j;
        }
    }
    return LITRYN_OK;
}

/* v times 2^scale: a left shift, or for a negative scale a division rounded toward negative
 * infinity; LIMIT past +-2^62. */
static litryn_result svg_scaled(int64_t v, int scale, int64_t *out)
{
    REQUIRE(scale > -63 && scale < 63);
    if (scale >= 0)
    {
        const int64_t most = INT64_C(1) << (62 - scale);
        if (v >= most || v <= -most)
        {
            return LITRYN_ERROR_LIMIT;
        }
        *out = v * (INT64_C(1) << scale);
        return LITRYN_OK;
    }
    const int64_t unit = INT64_C(1) << -scale;
    *out = v / unit - (v % unit < 0 ? 1 : 0);
    return LITRYN_OK;
}

/* The power of two a path in user units is flattened at (svg_on_path): user units times 2^scale
 * stand within a factor of two of the page's inches, from the largest part of the linear map
 * from user units onto the page (`map`), so the flattener's tolerance and grid, which are in
 * inches, are true on paper while lengths along the path keep their user-space ratios (SVG 2
 * measures a textPath in its text's user units, whatever map follows). */
static int svg_scale(const litryn_affine *map)
{
    const int64_t parts[4] = {map->a, map->b, map->c, map->d};
    uint64_t most = 0;
    for (size_t k = 0; k < 4; ++k)
    {
        const uint64_t m = parts[k] < 0 ? 0 - (uint64_t)parts[k] : (uint64_t)parts[k];
        most = m > most ? m : most;
    }
    int bit = 0;
    while (bit < 63 && most >> (bit + 1))
    {
        ++bit;
    }
    return most ? bit - 32 : 0;
}

/* One textPath's path (litryn_svg_text_path) at user units times 2^scale: its chords (each
 * subpath's from its own start, their lengths running on across a move, which takes no length,
 * SVG 1.1 §10.13.2), its length, whether it is one closed subpath, its start offset and the end
 * point its text after it goes on from, in user units (the reversed path's end, its start, for
 * side="right"). A path flattening refuses (a point past the grid) is *refused. */
typedef struct svg_path_state
{
    size_t path; /* One past its index; zero for none read. */
    litryn_vector chords;
    int64_t length, offset, end[2];
    bool closed;
} svg_path_state;

static litryn_result svg_path_read(paint_stream *t, const litryn_svg_drawing *d, size_t path,
                                   int scale, svg_path_state *out, bool *refused)
{
    const litryn_svg_text_path *tp = &d->paths[path - 1];
    REQUIRE(tp->first <= d->segment_count && tp->count <= d->segment_count - tp->first);
    out->path = path;
    out->chords.length = 0;
    out->length = 0;
    out->closed = false;
    static const size_t points[] = {1, 1, 2, 3, 0};
    litryn_vector scaled;
    TRY(litryn_vector_init(&scaled, t->s->allocator, sizeof(litryn_path_segment),
                           _Alignof(litryn_path_segment)));
    litryn_result r = charge(t->s, tp->count);
    for (size_t k = 0; r == LITRYN_OK && k < tp->count; ++k)
    {
        const litryn_path_segment *from = &d->segments[tp->first + k];
        litryn_path_segment seg = {.verb = from->verb};
        REQUIRE((unsigned)seg.verb <= LITRYN_PATH_CLOSE);
        for (size_t c = 0; r == LITRYN_OK && c < points[seg.verb]; ++c)
        {
            r = svg_scaled(from->x[c], scale, &seg.x[c]);
            r = r == LITRYN_OK ? svg_scaled(from->y[c], scale, &seg.y[c]) : r;
        }
        r = r == LITRYN_OK ? litryn_vector_append(&scaled, &seg, 1) : r;
    }
    const litryn_path_segment *segs = scaled.data;
    size_t subpaths = 0;
    for (size_t k = 0; r == LITRYN_OK && k < scaled.length;)
    {
        size_t end = k + 1;
        while (end < scaled.length && segs[end].verb != LITRYN_PATH_MOVE)
        {
            ++end;
        }
        const size_t was = out->chords.length;
        int64_t length = 0;
        bool closed = false;
        r = litryn_path_chords(segs + k, end - k, SIZE_MAX, 0, 0, &out->chords, &length, &closed);
        litryn_path_chord *c = out->chords.data;
        for (size_t m = was; r == LITRYN_OK && m < out->chords.length; ++m)
        {
            r = c[m].start <= INT64_MAX / 2 - out->length ? r : LITRYN_ERROR_LIMIT;
            c[m].start += r == LITRYN_OK ? out->length : 0;
        }
        r = r == LITRYN_OK && length > INT64_MAX / 2 - out->length ? LITRYN_ERROR_LIMIT : r;
        out->length += r == LITRYN_OK ? length : 0;
        out->closed = closed;
        subpaths += out->chords.length > was;
        k = end;
    }
    out->closed = out->closed && subpaths == 1;
    litryn_vector_destroy(&scaled);
    if (r == LITRYN_ERROR_LIMIT || r == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        *refused = true; /* Past the flattener's grid: refused at the image (3115). */
        return LITRYN_OK;
    }
    TRY(r);
    if (tp->percent)
    {
        TRY(litryn_turn_product(tp->offset, out->length, &out->offset));
    }
    else
    {
        TRY(svg_scaled(tp->offset, scale, &out->offset));
    }
    const litryn_path_chord *c = out->chords.data;
    const size_t n = out->chords.length;
    out->end[0] = out->end[1] = 0;
    if (n)
    {
        TRY(svg_scaled(tp->right ? c[0].x0 : c[n - 1].x1, -scale, &out->end[0]));
        TRY(svg_scaled(tp->right ? c[0].y0 : c[n - 1].y1, -scale, &out->end[1]));
    }
    return LITRYN_OK;
}

/* An outline `in` (user units, set on the line unbent: x along it, y across it) bent onto the
 * textPath read in `state` as a stretched glyph's is (method="stretch"), the line's x `left` (at
 * user units times 2^scale) at the path's start, appended to `out` in user units; `in` is left
 * scaled. */
static litryn_result svg_bend(const svg_path_state *state, const litryn_svg_text_path *tp,
                              int scale, int64_t left, litryn_path_segment *in, size_t count,
                              litryn_vector *out)
{
    const litryn_publishing_path bend = {.start = 0,
                                         .end = state->length,
                                         .length = state->length,
                                         .reversed = tp->right,
                                         .align = LITRYN_PUBLISHING_PATH_BASELINE,
                                         .effect = LITRYN_PUBLISHING_PATH_RAINBOW};
    static const size_t points[] = {1, 1, 2, 3, 0};
    for (size_t k = 0; k < count; ++k)
    {
        for (size_t c = 0; c < points[in[k].verb]; ++c)
        {
            TRY(svg_scaled(in[k].x[c], scale, &in[k].x[c]));
            TRY(svg_scaled(in[k].y[c], scale, &in[k].y[c]));
        }
    }
    const size_t was = out->length;
    TRY(litryn_glyph_geometry_path_outline(&bend, state->chords.data, state->chords.length, left, 0,
                                           in, count, out));
    litryn_path_segment *q = (litryn_path_segment *)out->data + was;
    for (size_t k = 0; k < out->length - was; ++k)
    {
        for (size_t c = 0; c < points[q[k].verb]; ++c)
        {
            TRY(svg_scaled(q[k].x[c], -scale, &q[k].x[c]));
            TRY(svg_scaled(q[k].y[c], -scale, &q[k].y[c]));
        }
    }
    return LITRYN_OK;
}

/* A positioned text's glyphs on their textPaths (SVG 2 §11.8.3, "Position on path"), after its
 * chunks are anchored: a cluster whose advance midpoint `mid` plus the start offset lies off an
 * open path is hidden; on one closed subpath it is hidden past the length its anchor allows and
 * wraps (mid modulo the length). Otherwise, at the place that far along the path (from its end,
 * backwards, for side="right") with unit tangent t, its glyphs keep their offsets (u, v) from the
 * midpoint and the path, turned onto it: (tx u - ty v, ty u + tx v), the glyph turned by t after
 * its own rotate (method="align"); or each point of its outline (x, y) stands at the place x along
 * the path, y across it, as a path's paragraph box bends (litryn_glyph_geometry_path_outline,
 * method="stretch"). A run after a textPath, in its chunk, goes on from the path's end point: its
 * first character stands there. Lengths are taken at user units times 2^scale (svg_scale). */
static litryn_result svg_on_path(paint_stream *t, const litryn_svg_drawing *d, svg_layout *layout,
                                 int scale, bool *refused)
{
    litryn_native_scene *s = t->s;
    svg_path_state state = {0};
    TRY(litryn_vector_init(&state.chords, s->allocator, sizeof(litryn_path_chord),
                           _Alignof(litryn_path_chord)));
    litryn_vector outline, unbent, bent;
    litryn_result r = litryn_vector_init(&outline, s->allocator, sizeof(litryn_path_segment),
                                         _Alignof(litryn_path_segment));
    r = r == LITRYN_OK ? litryn_vector_init(&unbent, s->allocator, sizeof(litryn_path_segment),
                                            _Alignof(litryn_path_segment))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_init(&bent, s->allocator, sizeof(litryn_path_segment),
                                            _Alignof(litryn_path_segment))
                       : r;
    int64_t shift[2] = {0, 0};
    bool shifting = false; /* A run after a path has its shift. */
    for (size_t g = 0; r == LITRYN_OK && !*refused && g < layout->placed.length; ++g)
    {
        svg_placed *p = (svg_placed *)layout->placed.data + g;
        const size_t path = p->path ? p->path : p->after;
        if (!path)
        {
            shifting = false;
            continue;
        }
        if (state.path != path)
        {
            r = svg_path_read(t, d, path, scale, &state, refused);
            if (r != LITRYN_OK || *refused)
            {
                break;
            }
        }
        if (!p->path)
        {
            /* After the path: its first character at the path's end point. */
            if (!shifting)
            {
                shift[0] = state.end[0] - p->at[0];
                shift[1] = state.end[1] - p->at[1];
                shifting = true;
            }
            p->x += shift[0];
            p->y += shift[1];
            continue;
        }
        shifting = false;
        const litryn_svg_text_path *tp = &d->paths[path - 1];
        const litryn_path_chord *chords = state.chords.data;
        const size_t count = state.chords.length;
        int64_t mid = 0, along = 0, u = 0, v = 0;
        r = svg_scaled(p->mid, scale, &mid);
        r = r == LITRYN_OK && mid <= INT64_MAX / 4 && mid >= -INT64_MAX / 4 &&
                    state.offset <= INT64_MAX / 4 && state.offset >= -INT64_MAX / 4
                ? r
                : LITRYN_ERROR_LIMIT;
        if (r != LITRYN_OK)
        {
            break;
        }
        along = mid + state.offset;
        const int64_t length = state.length;
        bool hidden = !count;
        if (!state.closed)
        {
            hidden = hidden || along < 0 || along > length;
        }
        else if (!hidden)
        {
            /* Start: [0, length]; middle: half the length either way; end: [-length, 0]. */
            const unsigned char anchor = d->items[p->item].anchor;
            const int64_t low = anchor == 0 ? 0 : anchor == 1 ? -(length / 2) : -length;
            hidden = mid < low || mid > low + length;
            along = length ? along % length : 0;
            along += along < 0 ? length : 0;
        }
        p->hidden = hidden;
        if (hidden)
        {
            continue;
        }
        const int64_t at = tp->right ? length - along : along;
        int64_t point[2] = {0, 0}, turn[2] = {0, 0};
        r = litryn_path_place(chords, count, at, tp->right, point, turn);
        const int64_t axes[4] = {turn[0], turn[1], -turn[1], turn[0]};
        if (r == LITRYN_OK && tp->stretch)
        {
            /* Its outline where it stands along the path, unbent, then bent onto it: x stands at
             * x + along - mid, its midpoint where the cluster's stands. */
            p->bend_left = mid - along;
            unbent.length = 0;
            r = svg_glyph(t, p->face, p->glyph, p->size, p->upem, p->widen,
                          p->turned ? p->axes : NULL, p->x, p->y, &outline, &unbent);
            bent.length = 0;
            r = r == LITRYN_OK
                    ? svg_bend(&state, tp, scale, p->bend_left, unbent.data, unbent.length, &bent)
                    : r;
            p->bent_first = layout->bent.length;
            p->bent_count = bent.length;
            r = r == LITRYN_OK ? litryn_vector_append(&layout->bent, bent.data, bent.length) : r;
            if (r == LITRYN_OK && layout->boxed)
            {
                /* Its cell bent as its outline is, for the text's box (svg_text_box). */
                int64_t corner[4][2] = {{0}};
                r = svg_cell_corners(t, p, corner);
                litryn_path_segment cell[5] = {{.verb = LITRYN_PATH_MOVE},
                                               {.verb = LITRYN_PATH_LINE},
                                               {.verb = LITRYN_PATH_LINE},
                                               {.verb = LITRYN_PATH_LINE},
                                               {.verb = LITRYN_PATH_CLOSE}};
                for (size_t c = 0; c < 4; ++c)
                {
                    cell[c].x[0] = corner[c][0];
                    cell[c].y[0] = corner[c][1];
                }
                bent.length = 0;
                r = r == LITRYN_OK ? svg_bend(&state, tp, scale, p->bend_left, cell, 5, &bent) : r;
                p->celled = r == LITRYN_OK && litryn_path_bounds(bent.data, bent.length, p->cell);
            }
            continue;
        }
        /* Upright onto the path: its offset from the midpoint turned with it. */
        int64_t off[2] = {0, 0};
        r = r == LITRYN_OK ? svg_scaled(p->x - p->mid, scale, &u) : r;
        r = r == LITRYN_OK ? svg_scaled(p->y, scale, &v) : r;
        r = r == LITRYN_OK ? litryn_turn_apply(axes, u, v, off) : r;
        r = r == LITRYN_OK && point[0] <= INT64_MAX / 2 && point[0] >= -INT64_MAX / 2 &&
                    point[1] <= INT64_MAX / 2 && point[1] >= -INT64_MAX / 2 &&
                    off[0] <= INT64_MAX / 2 && off[0] >= -INT64_MAX / 2 &&
                    off[1] <= INT64_MAX / 2 && off[1] >= -INT64_MAX / 2
                ? r
            : r == LITRYN_OK ? LITRYN_ERROR_LIMIT
                             : r;
        r = r == LITRYN_OK ? svg_scaled(point[0] + off[0], -scale, &p->x) : r;
        r = r == LITRYN_OK ? svg_scaled(point[1] + off[1], -scale, &p->y) : r;
        if (r == LITRYN_OK)
        {
            int64_t turned[4] = {axes[0], axes[1], axes[2], axes[3]};
            if (p->turned)
            {
                /* Its own rotate first, then the path's turn. */
                int64_t inline_axis[2], block_axis[2];
                r = litryn_turn_apply(axes, p->axes[0], p->axes[1], inline_axis);
                r = r == LITRYN_OK ? litryn_turn_apply(axes, p->axes[2], p->axes[3], block_axis)
                                   : r;
                turned[0] = inline_axis[0];
                turned[1] = inline_axis[1];
                turned[2] = block_axis[0];
                turned[3] = block_axis[1];
            }
            memcpy(p->axes, turned, sizeof(turned));
            p->turned = true;
        }
    }
    litryn_vector_destroy(&bent);
    litryn_vector_destroy(&unbent);
    litryn_vector_destroy(&outline);
    litryn_vector_destroy(&state.chords);
    return r;
}

/* A positioned text's run at its item `k`: its glyphs placed by svg_text, from *next on, as one
 * record (svg_record); an unpainted run's only skipped, and a glyph hidden off its path. */
/* A run's or decoration's box gradient (litryn_svg_item.box_gradient) placed onto its text's box
 * of glyph cells (svg_text_box), into own->gradient or own->rgb; no fill without a box. A radial
 * one the box's map does not keep a circle refuses (3116, as a shape's), as does one past the
 * grid (3118). */
static litryn_result svg_box_paint(paint_stream *t, const litryn_svg_drawing *d,
                                   const svg_layout *layout, litryn_svg_item *own,
                                   litryn_authored_origin at)
{
    if (!own->box_gradient)
    {
        return LITRYN_OK;
    }
    REQUIRE(own->box_gradient <= d->gradient_count);
    bool none = !layout->boxed;
    litryn_svg_refusal why = LITRYN_SVG_ADMITTED;
    const double box[4] = {
        (double)layout->box[0] / 4294967296.0, (double)layout->box[1] / 4294967296.0,
        (double)layout->box[2] / 4294967296.0, (double)layout->box[3] / 4294967296.0};
    litryn_result r = LITRYN_OK;
    if (layout->boxed && !litryn_svg_gradient_place(&d->gradients[own->box_gradient - 1], d->stops,
                                                    box, &own->gradient, own->rgb, &none, &why))
    {
        r = effect_refused(t, at,
                           why == LITRYN_SVG_BOUND ? LITRYN_PUBLISHING_HINT_SVG_BOUND
                                                   : LITRYN_PUBLISHING_HINT_SVG_UNSUPPORTED);
        none = true;
    }
    own->unfilled = own->unfilled || none;
    return r;
}

/* A rectangle's outline from its corners (user units, Q31.32), appended to `kept`. */
static litryn_result svg_band(litryn_vector *kept, const int64_t corner[4][2])
{
    litryn_path_segment rect[5] = {{.verb = LITRYN_PATH_MOVE},
                                   {.verb = LITRYN_PATH_LINE},
                                   {.verb = LITRYN_PATH_LINE},
                                   {.verb = LITRYN_PATH_LINE},
                                   {.verb = LITRYN_PATH_CLOSE}};
    for (size_t c = 0; c < 4; ++c)
    {
        rect[c].x[0] = corner[c][0];
        rect[c].y[0] = corner[c][1];
    }
    return litryn_vector_append(kept, rect, 5);
}

/* A glyph's band of a decoration line (svg_decoration): its corners, user units, left top, right
 * top, right bottom, left bottom, from its pen position over its advance and the spacing after it
 * along its baseline (set through its own map), from `top` to `bottom` (user units, Q31.32, up
 * from the baseline) across it, along the image of its block axis. */
static litryn_result svg_band_corners(const svg_placed *g, int64_t top, int64_t bottom,
                                      int64_t corner[4][2])
{
    const int64_t bound = INT64_C(1) << 30;
    if (g->advance <= -bound || g->advance >= bound || g->offset <= -bound || g->offset >= bound)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const bool wide = g->widen[1] != 0;
    litryn_affine map;
    TRY(litryn_effect_glyph_map(g->size, g->upem, wide ? g->widen[0] : 1, wide ? g->widen[1] : 1,
                                g->turned ? g->axes : NULL, g->x, g->y, &map));
    int64_t ends[2][2];
    TRY(litryn_affine_apply(&map, -g->offset * (INT64_C(1) << 32), 0, &ends[0][0], &ends[0][1]));
    TRY(litryn_affine_apply(&map, (g->advance - g->offset) * (INT64_C(1) << 32), 0, &ends[1][0],
                            &ends[1][1]));
    /* The images of its inline and block axes (Q31.32; upright: x, and y down). */
    const double inline_x = g->turned ? (double)g->axes[0] / 4294967296.0 : 1;
    const double inline_y = g->turned ? (double)g->axes[1] / 4294967296.0 : 0;
    const double block_x = g->turned ? (double)g->axes[2] / 4294967296.0 : 0;
    const double block_y = g->turned ? (double)g->axes[3] / 4294967296.0 : 1;
    const double limit = 2305843009213693952.0; /* 2^61 */
    const double spacing = (double)g->spacing;
    const double across[4] = {(double)top, (double)top, (double)bottom, (double)bottom};
    for (size_t c = 0; c < 4; ++c)
    {
        const int64_t *end = ends[c == 1 || c == 2];
        const double along = c == 1 || c == 2 ? spacing : 0;
        const double x = (double)end[0] + along * inline_x - across[c] * block_x;
        const double y = (double)end[1] + along * inline_y - across[c] * block_y;
        if (!(x > -limit && x < limit && y > -limit && y < limit))
        {
            return LITRYN_ERROR_LIMIT;
        }
        corner[c][0] = (int64_t)x;
        corner[c][1] = (int64_t)y;
    }
    return LITRYN_OK;
}

/* A decoration band's frame (svg_decoration): its corners (svg_band_corners: left top, right
 * top, right bottom, left bottom) at `top` and `bottom` up from its baseline give its length
 * along it and the map from (u along from its start, v up from its baseline) to user units. */
typedef struct svg_band_frame
{
    double origin[2], along[2], up[2], length, bottom;
} svg_band_frame;

static bool svg_frame(const int64_t corner[4][2], int64_t top, int64_t bottom, svg_band_frame *f)
{
    const double dx = (double)(corner[1][0] - corner[0][0]),
                 dy = (double)(corner[1][1] - corner[0][1]);
    f->length = sqrt(dx * dx + dy * dy);
    if (!(f->length > 0) || top <= bottom)
    {
        return false;
    }
    const double across = (double)(top - bottom);
    f->along[0] = dx / f->length;
    f->along[1] = dy / f->length;
    f->up[0] = (double)(corner[0][0] - corner[3][0]) / across;
    f->up[1] = (double)(corner[0][1] - corner[3][1]) / across;
    f->origin[0] = (double)corner[3][0];
    f->origin[1] = (double)corner[3][1];
    f->bottom = (double)bottom;
    return true;
}

/* A point of the frame, (u along, v up), in user units, Q31.32. */
static litryn_result svg_frame_point(const svg_band_frame *f, double u, double v, int64_t *x,
                                     int64_t *y)
{
    const double limit = 2305843009213693952.0; /* 2^61 */
    const double px = f->origin[0] + u * f->along[0] + (v - f->bottom) * f->up[0];
    const double py = f->origin[1] + u * f->along[1] + (v - f->bottom) * f->up[1];
    if (!(px > -limit && px < limit && py > -limit && py < limit))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *x = (int64_t)llround(px);
    *y = (int64_t)llround(py);
    return LITRYN_OK;
}

/* A closed polygon of the frame's points (u, v pairs), appended to `kept`. */
static litryn_result svg_frame_polygon(paint_stream *t, litryn_vector *kept,
                                       const svg_band_frame *f, const double (*point)[2],
                                       size_t count)
{
    TRY(charge(t->s, count));
    TRY(litryn_vector_reserve(kept, kept->length + count + 1));
    for (size_t i = 0; i < count; ++i)
    {
        litryn_path_segment segment = {.verb = i ? LITRYN_PATH_LINE : LITRYN_PATH_MOVE};
        TRY(svg_frame_point(f, point[i][0], point[i][1], &segment.x[0], &segment.y[0]));
        TRY(litryn_vector_append(kept, &segment, 1));
    }
    const litryn_path_segment close = {.verb = LITRYN_PATH_CLOSE};
    return litryn_vector_append(kept, &close, 1);
}

/* A dot of the frame: a circle about (u, v) of radius `r`, four cubic quarters. */
static litryn_result svg_frame_dot(paint_stream *t, litryn_vector *kept, const svg_band_frame *f,
                                   double u, double v, double r)
{
    TRY(charge(t->s, 6));
    const double k = 0.5522847498307936 * r; /* A quarter circle's control distance. */
    const double at[4][2] = {{r, 0}, {0, r}, {-r, 0}, {0, -r}};
    litryn_path_segment segment[6] = {{.verb = LITRYN_PATH_MOVE}};
    TRY(svg_frame_point(f, u + r, v, &segment[0].x[0], &segment[0].y[0]));
    for (size_t q = 0; q < 4; ++q)
    {
        const double *a = at[q], *b = at[(q + 1) % 4];
        /* The tangent at a is a turned a quarter forwards, at b backwards. */
        const double c[3][2] = {{a[0] - k * a[1] / r, a[1] + k * a[0] / r},
                                {b[0] + k * b[1] / r, b[1] - k * b[0] / r},
                                {b[0], b[1]}};
        segment[q + 1].verb = LITRYN_PATH_CUBIC;
        for (size_t i = 0; i < 3; ++i)
        {
            TRY(svg_frame_point(f, u + c[i][0], v + c[i][1], &segment[q + 1].x[i],
                                &segment[q + 1].y[i]));
        }
    }
    segment[5].verb = LITRYN_PATH_CLOSE;
    return litryn_vector_append(kept, segment, 6);
}

/* The part of a dot of the frame (a circle about (u, v) of radius `r`) between `from` and `to`
 * along it: its arcs from the angle where u is `to` round to where it is `from`, above and below,
 * joined by the chords at either cut, each arc in cubic pieces of at most a quarter turn. */
static litryn_result svg_frame_dot_cut(paint_stream *t, litryn_vector *kept,
                                       const svg_band_frame *f, double u, double v, double r,
                                       double from, double to)
{
    const double pi = 3.14159265358979323846;
    const double hi = (to - u) / r, lo = (from - u) / r;
    /* The angles (from the u axis towards v) where the circle meets each cut. */
    const double right = hi >= 1 ? 0 : hi <= -1 ? pi : acos(hi);
    const double left = lo <= -1 ? pi : lo >= 1 ? 0 : acos(lo);
    if (!(right < left))
    {
        return LITRYN_OK;
    }
    const double arcs[2][2] = {{right, left}, {2 * pi - left, 2 * pi - right}};
    TRY(charge(t->s, 12));
    TRY(litryn_vector_reserve(kept, kept->length + 12));
    for (size_t a = 0; a < 2; ++a)
    {
        const double start = arcs[a][0], span = arcs[a][1] - arcs[a][0];
        const size_t pieces = span > pi / 2 ? 2 : 1; /* An arc is at most a half turn. */
        litryn_path_segment segment = {.verb = a ? LITRYN_PATH_LINE : LITRYN_PATH_MOVE};
        TRY(svg_frame_point(f, u + r * cos(start), v + r * sin(start), &segment.x[0],
                            &segment.y[0]));
        TRY(litryn_vector_append(kept, &segment, 1));
        const double step = span / (double)pieces, k = 4.0 / 3.0 * tan(step / 4) * r;
        for (size_t q = 0; q < pieces; ++q)
        {
            const double a0 = start + step * (double)q, a1 = a0 + step;
            const double c[3][2] = {{r * cos(a0) - k * sin(a0), r * sin(a0) + k * cos(a0)},
                                    {r * cos(a1) + k * sin(a1), r * sin(a1) - k * cos(a1)},
                                    {r * cos(a1), r * sin(a1)}};
            segment = (litryn_path_segment){.verb = LITRYN_PATH_CUBIC};
            for (size_t i = 0; i < 3; ++i)
            {
                TRY(svg_frame_point(f, u + c[i][0], v + c[i][1], &segment.x[i], &segment.y[i]));
            }
            TRY(litryn_vector_append(kept, &segment, 1));
        }
    }
    const litryn_path_segment close = {.verb = LITRYN_PATH_CLOSE};
    return litryn_vector_append(kept, &close, 1);
}

/* The parts of a decoration line kept along its frame where it skips ink (svg_band_keep): spans
 * of u, ascending and apart, `span` NULL for the whole line uncut. */
typedef struct svg_keep
{
    const double (*span)[2];
    size_t count;
} svg_keep;

/* The heights of a styled line about its solid band [bottom, top] (t its thickness), up from the
 * baseline: a double line's two bands, the second a half thickness away from the text (below an
 * underline, above an overline; a line-through's pair centred where its line is); a wavy line's
 * reach, four thicknesses from the line's edge nearest the text (centred for a line-through).
 * After Firefox's forms (CSS Text Decoration 3 §2.3 leaves their form to the user agent). */
static void svg_line_reach(unsigned line, double top, double bottom, double double_band[2][2],
                           double wave[2])
{
    const double th = top - bottom, centre = (top + bottom) / 2;
    if (line == LITRYN_SVG_UNDERLINE)
    {
        double_band[0][0] = top;
        double_band[0][1] = bottom;
        double_band[1][0] = bottom - th / 2;
        double_band[1][1] = bottom - 1.5 * th;
        wave[0] = top;
        wave[1] = top - 4 * th;
    }
    else if (line == LITRYN_SVG_OVERLINE)
    {
        double_band[0][0] = top + 1.5 * th;
        double_band[0][1] = top + th / 2;
        double_band[1][0] = top;
        double_band[1][1] = bottom;
        wave[0] = bottom + 4 * th;
        wave[1] = bottom;
    }
    else
    {
        double_band[0][0] = centre + 1.25 * th;
        double_band[0][1] = centre + 0.25 * th;
        double_band[1][0] = centre - 0.25 * th;
        double_band[1][1] = centre - 1.25 * th;
        wave[0] = centre + 2 * th;
        wave[1] = centre - 2 * th;
    }
}

/* A polyline offset by `h` to its left (up, in the frame), mitred: out has `count` points. */
static void svg_offset(const double (*c)[2], size_t count, double h, double (*out)[2])
{
    for (size_t i = 0; i < count; ++i)
    {
        double n[2][2] = {{0, 0}, {0, 0}};
        for (size_t s = 0; s < 2; ++s)
        {
            const size_t a = s ? i : i - 1;
            if ((!s && i == 0) || (s && i + 1 == count))
            {
                continue;
            }
            const double dx = c[a + 1][0] - c[a][0], dy = c[a + 1][1] - c[a][1];
            const double length = sqrt(dx * dx + dy * dy);
            n[s][0] = -dy / length;
            n[s][1] = dx / length;
        }
        if (i == 0)
        {
            n[0][0] = n[1][0];
            n[0][1] = n[1][1];
        }
        if (i + 1 == count)
        {
            n[1][0] = n[0][0];
            n[1][1] = n[0][1];
        }
        const double dot = 1 + n[0][0] * n[1][0] + n[0][1] * n[1][1];
        out[i][0] = c[i][0] + h * (n[0][0] + n[1][0]) / dot;
        out[i][1] = c[i][1] + h * (n[0][1] + n[1][1]) / dot;
    }
}

/* The points of a u-increasing polyline within [from, to], cut at both ends; their count. */
static size_t svg_clip_polyline(const double (*p)[2], size_t count, double from, double to,
                                double (*out)[2])
{
    size_t n = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const double *b = p[i];
        if (i)
        {
            const double *a = p[i - 1];
            for (size_t end = 0; end < 2; ++end)
            {
                const double cut = end ? to : from;
                if (a[0] < cut && b[0] > cut)
                {
                    out[n][0] = cut;
                    out[n][1] = a[1] + (cut - a[0]) / (b[0] - a[0]) * (b[1] - a[1]);
                    ++n;
                }
            }
        }
        if (b[0] >= from && b[0] <= to)
        {
            out[n][0] = b[0];
            out[n][1] = b[1];
            ++n;
        }
    }
    return n;
}

/* A styled line (dotted, dashed, wavy; svg_line_reach) of its frame, from its start over its
 * length, its pattern starting at the frame's start, cut at its end: dots of the line's
 * thickness about its centre, the first at the start, two thicknesses apart; dashes three
 * thicknesses long, three apart; a wave whose centre runs down at 45 degrees from its top at the
 * start across three thicknesses, flat two along its bottom, up across three and flat two along
 * its top, ten thicknesses a period, stroked the line's thickness wide with mitred corners. After
 * Firefox's forms, in whole multiples of the thickness where Firefox's own measure a little less
 * (CSS Text Decoration 3 §2.3 leaves their form to the user agent). */
static litryn_result svg_line_pattern(paint_stream *t, litryn_vector *kept, const svg_band_frame *f,
                                      unsigned style, unsigned line, double top, double bottom,
                                      const svg_keep *keep)
{
    const double th = top - bottom, centre = (top + bottom) / 2, length = f->length;
    const double whole[1][2] = {{0, length}};
    const double (*span)[2] = keep->span ? keep->span : whole;
    const size_t spans = keep->span ? keep->count : 1;
    if (style == LITRYN_SVG_DOTTED)
    {
        const double r = th / 2;
        for (double u = 0; u <= length; u += 2 * th)
        {
            /* Whole inside a kept span, else its parts in each it meets. */
            for (size_t k = 0; k < spans; ++k)
            {
                if (u + r <= span[k][0] || u - r >= span[k][1])
                {
                    continue;
                }
                TRY(!keep->span || (u - r >= span[k][0] && u + r <= span[k][1])
                        ? svg_frame_dot(t, kept, f, u, centre, r)
                        : svg_frame_dot_cut(t, kept, f, u, centre, r, span[k][0], span[k][1]));
            }
        }
        return LITRYN_OK;
    }
    if (style == LITRYN_SVG_DASHED)
    {
        for (double u = 0; u < length; u += 6 * th)
        {
            const double end = u + 3 * th < length ? u + 3 * th : length;
            for (size_t k = 0; k < spans; ++k)
            {
                const double from = u > span[k][0] ? u : span[k][0],
                             to = end < span[k][1] ? end : span[k][1];
                if (from < to)
                {
                    const double box[4][2] = {{from, top}, {to, top}, {to, bottom}, {from, bottom}};
                    TRY(svg_frame_polygon(t, kept, f, box, 4));
                }
            }
        }
        return LITRYN_OK;
    }
    double band[2][2], wave[2];
    svg_line_reach(line, top, bottom, band, wave);
    const double high = wave[0] - th / 2, low = wave[1] + th / 2, period = 10 * th;
    /* The centre line from a period before the start to one after the end. */
    const double periods = ceil(length / period) + 2;
    if (!(periods < 1e9))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t count = (size_t)periods * 4 + 1;
    /* The centre line, its two offsets, the shape (both offsets cut, two points more each) and
     * the lower offset cut. */
    if (count > (SIZE_MAX / sizeof(double[2]) - 6) / 6)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t room = 6 * count + 6;
    double (*c)[2] = NULL;
    TRY(litryn_allocate(t->s->allocator, room * sizeof(*c), _Alignof(double), (void **)&c));
    double (*upper)[2] = c + count, (*lower)[2] = c + 2 * count, (*shape)[2] = c + 3 * count,
           (*cut)[2] = c + 5 * count + 4;
    static const double step[4][2] = {{-2, 0}, {0, 0}, {3, 1}, {5, 1}};
    for (size_t i = 0; i < count; ++i)
    {
        const double base = -period + period * (double)(i / 4);
        c[i][0] = base + step[i % 4][0] * th;
        c[i][1] = step[i % 4][1] != 0 ? low : high;
    }
    svg_offset((const double (*)[2])c, count, th / 2, upper);
    svg_offset((const double (*)[2])c, count, -th / 2, lower);
    /* One outline for each kept span: its upper offset cut there, and its lower one back. */
    litryn_result r = LITRYN_OK;
    for (size_t k = 0; r == LITRYN_OK && k < spans; ++k)
    {
        const double from = span[k][0] > 0 ? span[k][0] : 0,
                     to = span[k][1] < length ? span[k][1] : length;
        size_t n = svg_clip_polyline((const double (*)[2])upper, count, from, to, shape);
        const size_t m = svg_clip_polyline((const double (*)[2])lower, count, from, to, cut);
        for (size_t i = 0; i < m; ++i)
        {
            shape[n + i][0] = cut[m - 1 - i][0];
            shape[n + i][1] = cut[m - 1 - i][1];
        }
        n += m;
        r = n >= 3 && from < to ? svg_frame_polygon(t, kept, f, (const double (*)[2])shape, n)
                                : LITRYN_OK;
    }
    litryn_deallocate(t->s->allocator, c, room * sizeof(*c), _Alignof(double));
    return r;
}

/* One band of decoration line `line` (corners at `top`, `bottom`) in its style: solid as its
 * corners, double as two bands, the others as svg_line_pattern draws them; where it skips ink,
 * only its parts in `keep`'s spans. */
static litryn_result svg_band_styled(paint_stream *t, litryn_vector *kept, const int64_t c[4][2],
                                     unsigned style, unsigned line, int64_t top, int64_t bottom,
                                     const svg_keep *keep)
{
    const bool solid = style == LITRYN_SVG_SOLID ||
                       (style == LITRYN_SVG_DOUBLE && line != LITRYN_SVG_LINE_THROUGH);
    if (solid && !keep->span)
    {
        TRY(svg_band(kept, c));
    }
    svg_band_frame f;
    if ((style == LITRYN_SVG_SOLID && !keep->span) || !svg_frame(c, top, bottom, &f))
    {
        return LITRYN_OK;
    }
    if (style != LITRYN_SVG_SOLID && style != LITRYN_SVG_DOUBLE)
    {
        return svg_line_pattern(t, kept, &f, style, line, (double)top, (double)bottom, keep);
    }
    const double whole[1][2] = {{0, f.length}};
    const double (*span)[2] = keep->span ? keep->span : whole;
    const size_t spans = keep->span ? keep->count : 1;
    double band[2][2], wave[2];
    svg_line_reach(line, (double)top, (double)bottom, band, wave);
    if (style == LITRYN_SVG_SOLID)
    {
        band[0][0] = band[1][0] = (double)top;
        band[0][1] = band[1][1] = (double)bottom;
    }
    for (size_t k = 0; k < 2; ++k)
    {
        /* The solid band itself is drawn above, from its corners, when it is whole. */
        const bool own = band[k][0] == (double)top && band[k][1] == (double)bottom;
        if ((own && (!solid || !keep->span)) || (style == LITRYN_SVG_SOLID && k))
        {
            continue;
        }
        for (size_t s = 0; s < spans; ++s)
        {
            const double box[4][2] = {{span[s][0], band[k][0]},
                                      {span[s][1], band[k][0]},
                                      {span[s][1], band[k][1]},
                                      {span[s][0], band[k][1]}};
            TRY(svg_frame_polygon(t, kept, &f, box, 4));
        }
    }
    return LITRYN_OK;
}

/* The band of decoration line `line` of `it`, up from a baseline (user units, Q31.32): its
 * decorating element's face's line (`face`, `upem`, one of its glyphs' faces) at its font size,
 * as the text writers draw a text line's (litryn_font_opentype_face_lines: an underline down
 * from the face's underline position, a line-through down from its strikeout position, an
 * overline up from its ascender, each its thickness: OpenType's post and OS/2 give the top of
 * each line). */
static litryn_result svg_band_line(paint_stream *t, const litryn_svg_item *it, litryn_u64 face,
                                   litryn_u32 upem, unsigned line, int64_t *top, int64_t *bottom)
{
    int64_t m[5];
    TRY(charge(t->s, 1));
    TRY(litryn_font_opentype_face_lines(t->s->fonts, (litryn_typesetting_face){.value = face}, m));
    const int64_t bound = INT64_C(1) << 30;
    for (size_t c = 0; c < 5; ++c)
    {
        if (m[c] <= -bound || m[c] >= bound)
        {
            return LITRYN_ERROR_LIMIT;
        }
    }
    const int64_t high = line == LITRYN_SVG_UNDERLINE  ? m[0]
                         : line == LITRYN_SVG_OVERLINE ? m[4] + m[1]
                                                       : m[2];
    const int64_t low = line == LITRYN_SVG_UNDERLINE  ? high - m[1]
                        : line == LITRYN_SVG_OVERLINE ? m[4]
                                                      : m[2] - m[3];
    TRY(litryn_layout_scale_design(high, it->size, upem, top));
    return litryn_layout_scale_design(low, it->size, upem, bottom);
}

/* Where decoration line `line` of `it` skips ink (text-decoration-skip-ink, CSS Text
 * Decoration 4 §2.6): an underline or overline, not under `none`, is interrupted across each
 * glyph it runs across (`members`, indices of `layout`'s glyphs; under `auto` not one of a Han,
 * Hiragana, Katakana, Bopomofo or Hangul run) from the least to the greatest u where the
 * glyph's outline meets the line's reach across (its band; a double line's two; a wave's
 * depth), widened by the line's thickness on either side, as Firefox 161 skips (Chrome 158
 * caps the widening at 13 CSS pixels). Into `spans` the kept parts of [0, the band's length]
 * along its frame (corners `c`), and *keep those, or the whole uncut where no glyph meets it.
 * The outlines are the glyphs' own, set where they stand (unbent: a bent band is cut before
 * it is bent, in its line's space), so the cut is the glyphs' exactly. */
static litryn_result svg_band_keep(paint_stream *t, const litryn_svg_item *it,
                                   const svg_layout *layout, const litryn_vector *members,
                                   const int64_t c[4][2], unsigned line, int64_t top,
                                   int64_t bottom, litryn_vector *outline, litryn_vector *ink,
                                   litryn_vector *spans, svg_keep *keep)
{
    *keep = (svg_keep){0};
    svg_band_frame f;
    if (it->skip_ink == LITRYN_SVG_SKIP_NONE || line == LITRYN_SVG_LINE_THROUGH ||
        !svg_frame(c, top, bottom, &f))
    {
        return LITRYN_OK;
    }
    const double th = (double)(top - bottom);
    double band[2][2], wave[2], low = (double)bottom, high = (double)top;
    svg_line_reach(line, (double)top, (double)bottom, band, wave);
    if (it->decoration_style == LITRYN_SVG_DOUBLE)
    {
        high = band[0][0];
        low = band[1][1];
    }
    else if (it->decoration_style == LITRYN_SVG_WAVY)
    {
        high = wave[0];
        low = wave[1];
    }
    const double det = f.along[0] * f.up[1] - f.along[1] * f.up[0];
    const double widen = th * sqrt(f.up[0] * f.up[0] + f.up[1] * f.up[1]);
    if (!(det != 0) || !(widen > 0))
    {
        return LITRYN_OK;
    }
    const svg_placed *placed = layout->placed.data;
    const size_t *member = members->data;
    spans->length = 0;
    /* The gaps first, each at its place among those before (nearly in order already). */
    for (size_t m = 0; m < members->length; ++m)
    {
        const svg_placed *g = &placed[member[m]];
        if (g->cjk && it->skip_ink == LITRYN_SVG_SKIP_AUTO)
        {
            continue;
        }
        ink->length = 0;
        TRY(svg_glyph(t, g->face, g->glyph, g->size, g->upem, g->widen, g->turned ? g->axes : NULL,
                      g->x, g->y, outline, ink));
        static const size_t degree[] = {0, 1, 2, 3, 0};
        const litryn_path_segment *q = ink->data;
        double least = INFINITY, most = -INFINITY, pen[2] = {0, 0}, start[2] = {0, 0};
        TRY(charge(t->s, ink->length));
        for (size_t k = 0; k < ink->length; ++k)
        {
            double p[4][2];
            p[0][0] = pen[0];
            p[0][1] = pen[1];
            const size_t d = (unsigned)q[k].verb <= LITRYN_PATH_CLOSE ? degree[q[k].verb] : 0;
            const size_t points = q[k].verb == LITRYN_PATH_MOVE ? 1 : d;
            for (size_t i = 0; i < points; ++i)
            {
                /* (u, v) of the point: its offset from the frame's origin in along and up. */
                const double x = (double)q[k].x[i] - f.origin[0],
                             y = (double)q[k].y[i] - f.origin[1];
                p[q[k].verb == LITRYN_PATH_MOVE ? 0 : i + 1][0] = (x * f.up[1] - y * f.up[0]) / det;
                p[q[k].verb == LITRYN_PATH_MOVE ? 0 : i + 1][1] =
                    f.bottom + (f.along[0] * y - f.along[1] * x) / det;
            }
            if (q[k].verb == LITRYN_PATH_MOVE)
            {
                memcpy(start, p[0], sizeof(start));
                memcpy(pen, p[0], sizeof(pen));
                continue;
            }
            if (q[k].verb == LITRYN_PATH_CLOSE)
            {
                p[1][0] = start[0];
                p[1][1] = start[1];
                litryn_text_svg_band_reach((const double (*)[2])p, 1, low, high, &least, &most);
                memcpy(pen, start, sizeof(pen));
                continue;
            }
            litryn_text_svg_band_reach((const double (*)[2])p, d, low, high, &least, &most);
            memcpy(pen, p[d], sizeof(pen));
        }
        if (!(least <= most))
        {
            continue;
        }
        const double gap[2] = {least - widen, most + widen};
        TRY(litryn_vector_append(spans, gap, 1));
        double (*all)[2] = spans->data;
        for (size_t k = spans->length - 1; k > 0 && all[k - 1][0] > all[k][0]; --k)
        {
            const double swap[2] = {all[k][0], all[k][1]};
            memcpy(all[k], all[k - 1], sizeof(swap));
            memcpy(all[k - 1], swap, sizeof(swap));
        }
    }
    /* The gaps, in order, turned in place into what lies between them within the band (one
     * more than there are gaps at most). */
    TRY(litryn_vector_reserve(spans, spans->length + 1));
    double (*all)[2] = spans->data;
    size_t kept = 0;
    double from = 0;
    bool cut = false;
    for (size_t k = 0; k <= spans->length; ++k)
    {
        const double to = k < spans->length ? all[k][0] : f.length;
        const double next = k < spans->length ? all[k][1] : f.length;
        if (k < spans->length && (all[k][1] <= 0 || all[k][0] >= f.length))
        {
            continue; /* Beyond the band. */
        }
        cut |= k < spans->length;
        if ((to < f.length ? to : f.length) > from)
        {
            all[kept][0] = from;
            all[kept][1] = to < f.length ? to : f.length;
            ++kept;
        }
        from = next > from ? next : from;
    }
    spans->length = kept;
    *keep =
        cut ? (svg_keep){.span = (const double (*)[2])spans->data, .count = kept} : (svg_keep){0};
    return LITRYN_OK;
}

/* A decoration's band (svg_band_styled) into `kept`: as it stands, or, for one of glyphs bent
 * along a path (`bent`, its first glyph), drawn on their line unbent and bent onto that path as
 * they are (svg_bend), `state` the path last read and `flat` room for the unbent band. */
static litryn_result svg_band_drawn(paint_stream *t, const litryn_svg_drawing *d,
                                    const svg_layout *layout, svg_path_state *state,
                                    const svg_placed *bent, litryn_vector *kept,
                                    litryn_vector *flat, const int64_t c[4][2], unsigned style,
                                    unsigned line, int64_t top, int64_t bottom,
                                    const svg_keep *keep)
{
    if (!bent)
    {
        return svg_band_styled(t, kept, c, style, line, top, bottom, keep);
    }
    if (state->path != bent->path)
    {
        bool refused = false;
        TRY(svg_path_read(t, d, bent->path, layout->scale, state, &refused));
        /* Read before, as its glyphs were bent along it. */
        REQUIRE(!refused);
    }
    flat->length = 0;
    TRY(svg_band_styled(t, flat, c, style, line, top, bottom, keep));
    TRY(charge(t->s, 1));
    return svg_bend(state, &d->paths[bent->path - 1], layout->scale, bent->bend_left, flat->data,
                    flat->length, kept);
}

/* The decoration `it` (litryn_svg_item.decoration, CSS Text Decoration 3 §2) of a laid-out text:
 * each line a band of its decorating element's face at its size (svg_band_line), one position and
 * thickness across each glyph of the runs it decorates, on that glyph's baseline
 * (svg_band_corners). Along one baseline the bands of glyphs set upright in
 * order join into one, across any gap (`dx`, `x`, textLength's steps); a glyph turned (`rotate`,
 * a path) takes its own. Glyphs bent along a path (`method="stretch"`) join likewise on their
 * line unbent, on one path from one place on it (a closed path's wrap parts them), and their band
 * is bent onto the path as their outlines are (svg_bend): one ribbon along it, its pattern
 * following it. Painted as a run is, in its element's paint. */
static litryn_result svg_decoration(paint_stream *t, const litryn_svg_drawing *d,
                                    const litryn_svg_item *it, const svg_layout *layout,
                                    size_t source, bool k100, litryn_authored_origin at)
{
    const svg_placed *p = layout->placed.data;
    litryn_vector kept;
    TRY(litryn_vector_init(&kept, t->s->allocator, sizeof(litryn_path_segment),
                           _Alignof(litryn_path_segment)));
    litryn_vector flat;
    litryn_result r = litryn_vector_init(&flat, t->s->allocator, sizeof(litryn_path_segment),
                                         _Alignof(litryn_path_segment));
    svg_path_state state = {0};
    r = r == LITRYN_OK ? litryn_vector_init(&state.chords, t->s->allocator,
                                            sizeof(litryn_path_chord), _Alignof(litryn_path_chord))
                       : r;
    /* The glyphs of the band being joined, and room to skip their ink (svg_band_keep). */
    litryn_vector members = {0}, outline = {0}, ink = {0}, spans = {0};
    r = r == LITRYN_OK
            ? litryn_vector_init(&members, t->s->allocator, sizeof(size_t), _Alignof(size_t))
            : r;
    r = r == LITRYN_OK ? litryn_vector_init(&outline, t->s->allocator, sizeof(litryn_path_segment),
                                            _Alignof(litryn_path_segment))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_init(&ink, t->s->allocator, sizeof(litryn_path_segment),
                                            _Alignof(litryn_path_segment))
                       : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&spans, t->s->allocator, sizeof(double[2]), _Alignof(double))
            : r;
    svg_keep keep = {0};
    /* The decorating element's face: that of its first glyph set in its own family, weight and
     * style, else of its first glyph (one position and thickness across it, CSS Text Decoration 3
     * §2.4, as Firefox draws them). */
    const svg_placed *own_face = NULL, *any_face = NULL;
    for (size_t k = 0; k < layout->placed.length && !own_face; ++k)
    {
        const svg_placed *g = &p[k];
        if (g->item < it->decorated[0] || g->item >= it->decorated[1])
        {
            continue;
        }
        const litryn_svg_item *run = &d->items[g->item];
        any_face = any_face ? any_face : g;
        own_face = run->family_length == it->family_length && run->weight == it->weight &&
                           run->italic == it->italic &&
                           !memcmp(d->text + run->family_first, d->text + it->family_first,
                                   it->family_length)
                       ? g
                       : NULL;
    }
    own_face = own_face ? own_face : any_face;
    for (unsigned line = 1; own_face && r == LITRYN_OK && line <= 4; line <<= 1)
    {
        int64_t top = 0, bottom = 0;
        r = it->decoration & line
                ? svg_band_line(t, it, own_face->face, own_face->upem, line, &top, &bottom)
                : LITRYN_OK;
        if (r == LITRYN_OK && it->thick)
        {
            /* text-decoration-thickness: the face's line's edge nearest the text kept, so an
             * underline grows down from its top and an overline up from the ascender; a
             * line-through keeps its centre (as Firefox 161 draws them). */
            const int64_t centre = bottom + (top - bottom) / 2;
            top = line == LITRYN_SVG_UNDERLINE  ? top
                  : line == LITRYN_SVG_OVERLINE ? bottom + it->thickness
                                                : centre + it->thickness / 2;
            bottom = top - it->thickness;
        }
        if (r == LITRYN_OK && top <= bottom)
        {
            continue; /* No thickness: no line. */
        }
        /* The band being joined, upright, whether one is open, and the bent glyph it starts at
         * (its path and its place on it), if bent. */
        int64_t band[4][2] = {{0}};
        bool open = false;
        const svg_placed *bent = NULL;
        for (size_t k = 0; r == LITRYN_OK && (it->decoration & line) && k <= layout->placed.length;
             ++k)
        {
            const svg_placed *g = k < layout->placed.length ? &p[k] : NULL;
            if (g && (g->item < it->decorated[0] || g->item >= it->decorated[1] || g->hidden ||
                      (!g->advance && !g->spacing)))
            {
                continue;
            }
            int64_t corner[4][2];
            r = g ? svg_band_corners(g, top, bottom, corner) : LITRYN_OK;
            const bool along = g && g->bent_count && bent && g->path == bent->path &&
                               g->bend_left == bent->bend_left;
            if (r == LITRYN_OK && g && open && !g->turned && corner[0][1] == band[0][1] &&
                corner[3][1] == band[3][1] && corner[0][0] >= band[0][0] &&
                (g->bent_count ? along : !bent))
            {
                /* Joined: upright on the open band's baseline, at or after its start, bent along
                 * the same path from the same place, or unbent. */
                band[1][0] = band[2][0] = corner[1][0] > band[1][0] ? corner[1][0] : band[1][0];
                r = litryn_vector_append(&members, &k, 1);
                continue;
            }
            r = r == LITRYN_OK && open
                    ? svg_band_keep(t, it, layout, &members, (const int64_t (*)[2])band, line, top,
                                    bottom, &outline, &ink, &spans, &keep)
                    : r;
            r = r == LITRYN_OK && open
                    ? svg_band_drawn(t, d, layout, &state, bent, &kept, &flat,
                                     (const int64_t (*)[2])band, it->decoration_style, line, top,
                                     bottom, &keep)
                    : r;
            open = false;
            bent = NULL;
            members.length = 0;
            r = r == LITRYN_OK && g ? litryn_vector_append(&members, &k, 1) : r;
            if (r == LITRYN_OK && g && g->turned)
            {
                r = svg_band_keep(t, it, layout, &members, (const int64_t (*)[2])corner, line, top,
                                  bottom, &outline, &ink, &spans, &keep);
                r = r == LITRYN_OK ? svg_band_drawn(t, d, layout, &state, g->bent_count ? g : NULL,
                                                    &kept, &flat, (const int64_t (*)[2])corner,
                                                    it->decoration_style, line, top, bottom, &keep)
                                   : r;
                members.length = 0;
            }
            else if (r == LITRYN_OK && g)
            {
                memcpy(band, corner, sizeof(band));
                open = true;
                bent = g->bent_count ? g : NULL;
            }
        }
    }
    litryn_svg_item own = *it;
    r = r == LITRYN_OK ? svg_box_paint(t, d, layout, &own, at) : r;
    r = r == LITRYN_OK ? svg_record(t, d, &own, &kept, source, k100) : r;
    litryn_vector_destroy(&kept);
    litryn_vector_destroy(&flat);
    litryn_vector_destroy(&state.chords);
    litryn_vector_destroy(&members);
    litryn_vector_destroy(&outline);
    litryn_vector_destroy(&ink);
    litryn_vector_destroy(&spans);
    return r;
}

static litryn_result svg_placed_run(paint_stream *t, const litryn_svg_drawing *d,
                                    const litryn_svg_item *it, size_t k, const svg_layout *layout,
                                    size_t *next, size_t source, bool k100,
                                    litryn_authored_origin at)
{
    litryn_native_scene *s = t->s;
    const litryn_vector *placed = &layout->placed;
    const svg_placed *p = placed->data;
    litryn_vector kept, outline;
    TRY(litryn_vector_init(&kept, s->allocator, sizeof(litryn_path_segment),
                           _Alignof(litryn_path_segment)));
    litryn_result r = litryn_vector_init(&outline, s->allocator, sizeof(litryn_path_segment),
                                         _Alignof(litryn_path_segment));
    for (; r == LITRYN_OK && *next < placed->length && p[*next].item == k; ++*next)
    {
        const svg_placed *g = &p[*next];
        if (it->unpainted || g->hidden)
        {
            continue;
        }
        if (g->bent_count)
        {
            REQUIRE(g->bent_first <= layout->bent.length &&
                    g->bent_count <= layout->bent.length - g->bent_first);
            r = charge(s, 1);
            r = r == LITRYN_OK
                    ? litryn_vector_append(
                          &kept, (const litryn_path_segment *)layout->bent.data + g->bent_first,
                          g->bent_count)
                    : r;
            continue;
        }
        r = svg_glyph(t, g->face, g->glyph, g->size, g->upem, g->widen, g->turned ? g->axes : NULL,
                      g->x, g->y, &outline, &kept);
    }
    litryn_svg_item own = *it;
    r = r == LITRYN_OK && !it->unpainted ? svg_box_paint(t, d, layout, &own, at) : r;
    r = r == LITRYN_OK && !it->unpainted ? svg_record(t, d, &own, &kept, source, k100) : r;
    litryn_vector_destroy(&kept);
    litryn_vector_destroy(&outline);
    return r;
}

/* A placed SVG as native paint (above); in a document with a CMYK profile, its fills and strokes
 * in exactly #000 (an unset fill among them) print as K100. */
static litryn_result paint_drawing_items(paint_stream *t, const litryn_svg_drawing *d,
                                         const litryn_layout_unit clip[4],
                                         const litryn_layout_unit image[4], size_t source,
                                         litryn_authored_origin at, svg_layout *layout)
{
    size_t placed_next = 0; /* A positioned text's next glyph (svg_text). */
    size_t laid = SIZE_MAX; /* The first run of the text laid out last. */
    /* A decoration's box gradient asks every text's box (svg_text_box). */
    layout->want_box = false;
    for (size_t k = 0; k < d->item_count; ++k)
    {
        layout->want_box |=
            d->items[k].kind == LITRYN_SVG_TEXT_DECORATION && d->items[k].box_gradient;
    }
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
    /* Each scope's map from its user units onto the page (a textPath's scale, svg_scale); a map
     * past Q31.32 keeps its parent's. */
    layout->maps.length = 0;
    TRY(litryn_vector_append(&layout->maps, &inner.matrix, 1));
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
            const litryn_affine *outer_map =
                (const litryn_affine *)layout->maps.data + layout->maps.length - 1;
            litryn_affine map = *outer_map;
            (void)litryn_affine_multiply(outer_map, &it->matrix, &map);
            TRY(litryn_vector_append(&layout->maps, &map, 1));
            continue;
        }
        if (it->kind == LITRYN_SVG_CLOSE)
        {
            TRY(stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL));
            REQUIRE(layout->maps.length > 1);
            --layout->maps.length;
            continue;
        }
        if (it->kind == LITRYN_SVG_TEXT_DECORATION ||
            (it->kind == LITRYN_SVG_TEXT_RUN && it->place_count))
        {
            /* The text's layout: at its first run, or at its decoration drawn before that run. */
            size_t start = k;
            if (it->kind == LITRYN_SVG_TEXT_DECORATION)
            {
                REQUIRE(it->decorated[0] <= it->decorated[1] && it->decorated[1] <= d->item_count);
                start = SIZE_MAX;
                for (size_t q = it->decorated[0]; start == SIZE_MAX && q < it->decorated[1]; ++q)
                {
                    start = d->items[q].kind == LITRYN_SVG_TEXT_RUN && d->items[q].place_count
                                ? q
                                : SIZE_MAX;
                }
            }
            if (start != SIZE_MAX && start >= k && d->items[start].start && laid != start)
            {
                if (!t->s->fonts)
                {
                    TRY(effect_refused(t, at, LITRYN_PUBLISHING_HINT_SVG_TEXT));
                    continue;
                }
                bool refused = false;
                placed_next = 0;
                laid = start;
                const litryn_affine *map =
                    (const litryn_affine *)layout->maps.data + layout->maps.length - 1;
                TRY(svg_text(t, d, start, layout, svg_scale(map), at, &refused));
            }
            if (it->kind == LITRYN_SVG_TEXT_DECORATION)
            {
                TRY(start == SIZE_MAX || !t->s->fonts
                        ? LITRYN_OK
                        : svg_decoration(t, d, it, layout, source, k100, at));
                continue;
            }
            TRY(svg_placed_run(t, d, it, k, layout, &placed_next, source, k100, at));
            continue;
        }
        if (it->kind == LITRYN_SVG_TEXT_RUN)
        {
            TRY(svg_run(t, d, it, source, k100, at));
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
            TRY(hold_dash(t->s, it->dash_count ? d->dashes + it->dash_first : NULL, it->dash_count,
                          &paint));
        }
        else
        {
            paint.even_odd = it->even_odd;
            TRY(svg_gradient(t->s, d, &it->gradient, &paint.gradient));
        }
        TRY(stream_add(t, &paint));
    }
    TRY(stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL));
    return stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL);
}

static litryn_result paint_drawing(paint_stream *t, const litryn_svg_drawing *d,
                                   const litryn_layout_unit clip[4],
                                   const litryn_layout_unit image[4], size_t source,
                                   litryn_authored_origin at)
{
    svg_layout layout = {0};
    litryn_allocator a = t->s->allocator;
    litryn_result r =
        litryn_vector_init(&layout.placed, a, sizeof(svg_placed), _Alignof(svg_placed));
    r = r == LITRYN_OK ? litryn_vector_init(&layout.bent, a, sizeof(litryn_path_segment),
                                            _Alignof(litryn_path_segment))
                       : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&layout.maps, a, sizeof(litryn_affine), _Alignof(litryn_affine))
            : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&layout.chunks, a, sizeof(svg_chunk), _Alignof(svg_chunk))
            : r;
    r = r == LITRYN_OK ? paint_drawing_items(t, d, clip, image, source, at, &layout) : r;
    litryn_vector_destroy(&layout.chunks);
    litryn_vector_destroy(&layout.maps);
    litryn_vector_destroy(&layout.bent);
    litryn_vector_destroy(&layout.placed);
    return r;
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
               ? paint_drawing(t, resource.drawing, box.clip, box.image, source, g->declaration)
               : LITRYN_OK;
}
#endif

/* `count` lengths from `dash`, an odd pattern written twice as PDF and SVG both repeat it, held
 * for the scene's life (litryn_native_scene.held), which `paint` borrows. */
static litryn_result hold_dash(litryn_native_scene *s, const litryn_layout_unit *dash, size_t count,
                               litryn_text_svg_graphic *paint)
{
    paint->dash = NULL;
    paint->dash_count = 0;
    if (!count)
    {
        return LITRYN_OK;
    }
    REQUIRE(dash && count <= SIZE_MAX / 2);
    const size_t period = count % 2 ? 2 * count : count;
    litryn_vector held;
    TRY(litryn_vector_init(&held, s->allocator, sizeof(litryn_layout_unit),
                           _Alignof(litryn_layout_unit)));
    litryn_result r = litryn_vector_reserve_exact(&held, period);
    r = r == LITRYN_OK ? litryn_vector_reserve(&s->held, s->held.length + 1) : r;
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&held);
        return r;
    }
    for (size_t k = 0; k < period; ++k)
    {
        (void)litryn_vector_append(&held, &dash[k % count], 1);
    }
    paint->dash = held.data;
    paint->dash_count = period;
    return litryn_vector_append(&s->held, &held, 1); /* Reserved: it owns the lengths now. */
}

/* `count` stops from `stops`, held for the scene's life (litryn_native_scene.held), which
 * `gradient` borrows. */
static litryn_result hold_stops(litryn_native_scene *s, const litryn_gradient_stop *stops,
                                size_t count, litryn_text_svg_gradient *gradient)
{
    gradient->stops = NULL;
    gradient->count = 0;
    if (!count)
    {
        return LITRYN_OK;
    }
    litryn_vector held;
    TRY(litryn_vector_init(&held, s->allocator, sizeof(litryn_gradient_stop),
                           _Alignof(litryn_gradient_stop)));
    litryn_result r = litryn_vector_reserve_exact(&held, count);
    r = r == LITRYN_OK ? litryn_vector_reserve(&s->held, s->held.length + 1) : r;
    r = r == LITRYN_OK ? litryn_vector_append(&held, stops, count) : r;
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&held);
        return r;
    }
    gradient->stops = held.data;
    gradient->count = count;
    return litryn_vector_append(&s->held, &held, 1); /* Reserved: it owns the stops now. */
}

/* A placed SVG's gradient fill, its geometry in user units as a shape's (paint_drawing_items),
 * its stops, of `d`'s, held for the scene's life as hold_stops holds them. */
static litryn_result svg_gradient(litryn_native_scene *s, const litryn_svg_drawing *d,
                                  const litryn_svg_gradient *g, litryn_text_svg_gradient *out)
{
    *out = (litryn_text_svg_gradient){
        .radial = g->radial, .placed = g->count != 0, .angle_denominator = 1};
    memcpy(out->geometry, g->geometry, sizeof(g->geometry));
    if (!g->count)
    {
        return LITRYN_OK;
    }
    REQUIRE(g->first <= d->stop_count && g->count <= d->stop_count - g->first);
    litryn_vector held;
    TRY(litryn_vector_init(&held, s->allocator, sizeof(litryn_gradient_stop),
                           _Alignof(litryn_gradient_stop)));
    litryn_result r = litryn_vector_reserve_exact(&held, g->count);
    r = r == LITRYN_OK ? litryn_vector_reserve(&s->held, s->held.length + 1) : r;
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&held);
        return r;
    }
    for (size_t c = 0; c < g->count; ++c)
    {
        const litryn_svg_stop *stop = &d->stops[g->first + c];
        const litryn_gradient_stop held_stop = {
            .rgb = (litryn_u32)stop->rgb[0] << 16 | (litryn_u32)stop->rgb[1] << 8 | stop->rgb[2],
            .at = {.numerator = stop->at_numerator, .denominator = stop->at_denominator}};
        (void)litryn_vector_append(&held, &held_stop, 1); /* Reserved. */
    }
    out->stops = held.data;
    out->count = g->count;
    return litryn_vector_append(&s->held, &held, 1); /* Reserved: it owns the stops now. */
}

/* A stroke's line on its paint record (LANGUAGE §5): caps, joins, alignment and dashes, its dash
 * read in the stream's lists and materialized once (hold_dash). */
static litryn_result line_style(paint_stream *t, const litryn_line_value *l,
                                litryn_text_svg_graphic *paint)
{
    paint->cap = l->cap;
    paint->join = l->join;
    paint->align = l->align;
    paint->dash = NULL;
    paint->dash_count = 0;
    if (!l->dash_count)
    {
        return LITRYN_OK;
    }
    const litryn_quantity_length *dash = NULL;
    size_t n = 0;
    REQUIRE(litryn_stop_table_dash(t->stops, l->dash, &dash, &n) && n == l->dash_count);
    litryn_vector units;
    TRY(litryn_vector_init(&units, t->s->allocator, sizeof(litryn_layout_unit),
                           _Alignof(litryn_layout_unit)));
    litryn_result r = litryn_vector_reserve(&units, n);
    for (size_t k = 0; r == LITRYN_OK && k < n; ++k)
    {
        litryn_layout_unit length = 0;
        r = litryn_layout_from_length(dash[k], &length);
        r = r == LITRYN_OK && length <= 0 ? LITRYN_ERROR_INVALID_ARGUMENT : r;
        r = r == LITRYN_OK ? litryn_vector_append(&units, &length, 1) : r;
    }
    r = r == LITRYN_OK ? hold_dash(t->s, units.data, units.length, paint) : r;
    litryn_vector_destroy(&units);
    return r;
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

/* An arrowhead (LANGUAGE §5), filled in its stroke's paint after it: one more record of the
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

/* A stroke's record, beneath its shape's fill when its `line` is aligned outside it (where it
 * never meets the fill, and a fill covers any part of an outline drawn over itself), else over
 * it; then its arrowheads. */
static litryn_result paint_stroke(paint_stream *t, const litryn_line_value *line,
                                  const litryn_text_svg_graphic *fill, bool filled,
                                  const litryn_text_svg_graphic *stroke)
{
    if (filled && line->align == LITRYN_LINE_ALIGN_OUTSIDE)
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

static litryn_result paint_shape(paint_stream *t, const litryn_publishing_graphic *g,
                                 const litryn_publishing_part_view *parts, size_t source,
                                 const litryn_publishing_stroke_edges *edges);
static litryn_result record_gradient(paint_stream *t, const litryn_gradient *g,
                                     litryn_text_svg_gradient *gr);

/* Whether two edges' strokes paint alike: paint, width, line and alignment. */
static bool edges_alike(const litryn_text_svg_graphic *a, const litryn_text_svg_graphic *b,
                        const litryn_line_value *la, const litryn_line_value *lb)
{
    if (a->stroke != b->stroke || memcmp(a->rgb, b->rgb, sizeof(a->rgb)) ||
        !litryn_ink_equal(&a->ink, &b->ink) || a->cap != b->cap || a->join != b->join ||
        la->align != lb->align || a->dash_count != b->dash_count ||
        !litryn_gradient_equal(&la->gradient, &lb->gradient))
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
 * `radius`, on an edge's line `shift` into the box (LANGUAGE §5): the arc about the corner's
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

/* An edge's gradient (LANGUAGE §5): it spans what its line stroking the whole of `outer` (left,
 * top, right, bottom: the box, or a table rule's table) would, outer grown by half its width
 * centred, its width aligned outside and nothing inside, placed relative to the record's corner, so
 * four edges alike paint exactly as that whole stroke. */
static litryn_result edge_gradient(paint_stream *t, const litryn_line_value *l,
                                   litryn_layout_unit width, const litryn_layout_unit outer[4],
                                   const litryn_text_svg_graphic *paint,
                                   litryn_text_svg_gradient *out)
{
    *out = (litryn_text_svg_gradient){0};
    TRY(record_gradient(t, &l->gradient, out));
    if (!out->count)
    {
        return LITRYN_OK;
    }
    const int64_t grow = l->align == LITRYN_LINE_ALIGN_INSIDE    ? 0
                         : l->align == LITRYN_LINE_ALIGN_OUTSIDE ? width
                                                                 : width / 2;
    const int64_t box[4] = {outer[0] - grow, outer[1] - grow, outer[2] + grow, outer[3] + grow};
    litryn_text_svg_gradient_span(out, box, paint->left, paint->top);
    return LITRYN_OK;
}

/* A box stroked by edge (LANGUAGE §5, §12), its fill `paint` first. Its edges, clockwise from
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
                                 const litryn_publishing_part_view *parts,
                                 const litryn_text_svg_graphic *paint, bool filled,
                                 const litryn_publishing_graphic_box *box,
                                 const litryn_publishing_stroke_edges *edges)
{
    litryn_publishing_edge_box at;
    TRY(litryn_publishing_edges_materialize(g, edges, &at));
    /* What a gradient edge spans: its box, or the table a rule belongs to (t->edge_span). */
    const litryn_layout_unit own[4] = {box->left, box->top, box->right, box->bottom};
    const litryn_layout_unit *outer = t->edge_span ? t->edge_span : own;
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
        TRY(edge_gradient(t, l, at.stroke[k], outer, paint, &stroke[k].gradient));
        stroke[k].outline_count = 0;
        TRY(line_style(t, l, &stroke[k]));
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
        const litryn_publishing_line_part line = {.line = edges->edge[0].line};
        const litryn_publishing_gradients gradients = {.fill = parts->gradients->fill,
                                                       .stroke = edges->edge[0].line.gradient};
        const litryn_publishing_part_view whole_parts = {
            .gradients = &gradients, .line = &line, .corner = parts->corner};
        whole.lengths[4] = edges->edge[0].line.width;
        memcpy(whole.stroke_rgb, stroke[0].rgb, sizeof(whole.stroke_rgb));
        whole.stroke_ink = stroke[0].ink;
        return paint_shape(t, &whole, &whole_parts, paint->source, NULL);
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

/* A gradient (LANGUAGE §5) exact as the graph resolved it, spanning the record's box, its stops
 * read in the stream's lists and held (hold_stops). */
static litryn_result record_gradient(paint_stream *t, const litryn_gradient *g,
                                     litryn_text_svg_gradient *gr)
{
    if (!g->count)
    {
        return LITRYN_OK;
    }
    const litryn_gradient_stop *stops = NULL;
    size_t count = 0;
    REQUIRE(litryn_stop_table_gradient(t->stops, g->stops, &stops, &count) && count == g->count &&
            count >= 2);
    gr->radial = g->radial;
    gr->angle_negative = g->angle.negative;
    gr->angle_numerator = g->angle.numerator;
    gr->angle_denominator = g->angle.denominator;
    return hold_stops(t->s, stops, count, gr);
}

/* A stroke's gradient (LANGUAGE §5), exact as the graph resolved it, spanning the box its line
 * paints (litryn_text_svg_stroke_span). */
static litryn_result stroke_gradient(paint_stream *t, const litryn_gradient *g,
                                     litryn_text_svg_graphic *stroke)
{
    stroke->gradient = (litryn_text_svg_gradient){0};
    TRY(record_gradient(t, g, &stroke->gradient));
    litryn_text_svg_stroke_span(stroke);
    return LITRYN_OK;
}

/* A shape's fill: its colour, or a gradient exact as the graph resolved it. */
static litryn_result fill_paint(paint_stream *t, const litryn_publishing_graphic *g,
                                const litryn_publishing_part_view *parts,
                                litryn_text_svg_graphic *paint)
{
    memcpy(paint->rgb, g->rgb, sizeof(paint->rgb));
    paint->ink = g->ink;
    /* A line's paint is its stroke. */
    paint->overprint =
        (g->overprint & (g->kind == LITRYN_PUBLISHING_LINE ? LITRYN_PUBLISHING_STROKED
                                                           : LITRYN_PUBLISHING_FILLED)) != 0;
    return record_gradient(t, &parts->gradients->fill, &paint->gradient);
}

/* A shape with its `parts`, `edges` its stroke's edges when written by edge (NULL: none, or the
 * graph's row). */
static litryn_result paint_shape(paint_stream *t, const litryn_publishing_graphic *g,
                                 const litryn_publishing_part_view *parts, size_t source,
                                 const litryn_publishing_stroke_edges *edges)
{
    litryn_text_svg_graphic paint = {.source = source, .page = t->page, .before_line = t->before};
    TRY(fill_paint(t, g, parts, &paint));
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
        TRY(litryn_publishing_graphic_materialize(&placed, &parts->corner->corner, &origin));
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
        TRY(line_style(t, &parts->line->line, &stroke));
        TRY(stroke_gradient(t, &parts->gradients->stroke, &stroke));
        TRY(paint_stroke(t, &parts->line->line, &paint, filled, &stroke));
        for (size_t end = 0; end < 2; ++end)
        {
            const unsigned kind = end ? parts->line->line.end : parts->line->line.start;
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
    TRY(litryn_publishing_graphic_materialize(g, &parts->corner->corner, &box));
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
        TRY(line_style(t, &parts->line->line, &paint));
        TRY(stroke_gradient(t, &parts->gradients->fill, &paint));
        TRY(stream_add(t, &paint));
        /* Its arrowheads, at its start and its end, pointing away from it. */
        const int64_t start[2] = {box.left, box.top}, end[2] = {box.right, box.bottom};
        const int64_t back[2] = {box.left - box.right, box.top - box.bottom};
        const int64_t on[2] = {box.right - box.left, box.bottom - box.top};
        if (parts->line->line.start)
        {
            TRY(paint_head(t, &paint, parts->line->line.start, start, back));
        }
        return parts->line->line.end ? paint_head(t, &paint, parts->line->line.end, end, on)
                                     : LITRYN_OK;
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
    /* A rectangle with a rounded corner is its own outline too (LANGUAGE §5); with none it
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
        return paint_edges(t, g, parts, &paint, filled, &box,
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
    TRY(line_style(t, &parts->line->line, &stroke));
    TRY(stroke_gradient(t, &parts->gradients->stroke, &stroke));
    return paint_stroke(t, &parts->line->line, &paint, filled, &stroke);
}

/* A graphic of the graph (a drawn shape or a frame's paint), its parts its rows. */
static litryn_result paint_graphic(paint_stream *t, const litryn_publishing_graphic *g,
                                   size_t source)
{
    const litryn_publishing_part_view parts = litryn_publishing_graphic_parts(t->model, g);
    return paint_shape(t, g, &parts, source, NULL);
}

/* A frame's own paint (LANGUAGE §5): its fill and stroke as a rectangle of its box `lengths`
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

/* The column of display line `local` that a paragraph box spans, where layout placed it: a nudged
 * line's box stands moved with it (litryn_glyph_geometry_line.nudge), its box does not. */
static litryn_line_box box_column(const litryn_text_display_view *d, size_t local)
{
    if (d->line_columns)
    {
        return d->line_columns[local];
    }
    litryn_line_box box = d->line_boxes[local];
    box.left -= d->lines[local].nudge[0];
    box.right -= d->lines[local].nudge[0];
    box.top -= d->lines[local].nudge[1];
    box.bottom -= d->lines[local].nudge[1];
    return box;
}

/* One band of a frame's columns' rules (paint_frame_rules): in each gutter whose two columns
 * (bits of `held`) hold a line, a line down its middle from `top` to `foot`. */
static litryn_result paint_band_rules(paint_stream *t, const litryn_publishing_frame *f,
                                      litryn_layout_unit left, litryn_layout_unit column,
                                      litryn_layout_unit gutter, unsigned held,
                                      litryn_layout_unit top, litryn_layout_unit foot)
{
    if (foot <= top)
    {
        return LITRYN_OK;
    }
    for (litryn_layout_unit k = 1; k < (litryn_layout_unit)f->columns; ++k)
    {
        if ((held >> (k - 1) & 3u) != 3u)
        {
            continue; /* A column holding no line in the band has no rule beside it. */
        }
        litryn_publishing_graphic rule = t->model->frame_paints[f->rule_box - 1];
        rule.lengths[0] = unit_length(left + k * column + (k - 1) * gutter + gutter / 2);
        rule.lengths[1] = unit_length(top);
        rule.lengths[2] = unit_length(0);
        rule.lengths[3] = unit_length(foot - top);
        TRY(paint_graphic(t, &rule, t->next_source++));
    }
    return LITRYN_OK;
}

/* A frame's column rules (LANGUAGE §5): in each band of its columns on this page, in each gutter
 * between two columns that hold a line of the band, a line down the gutter's middle from the
 * band's top to its last line's foot, in the frame's coordinates, as a \line with the rule's
 * stroke, each a paint source no object owns. A span band has none and ends the band above it.
 * The frame's lines are the scene's from `before` on at this frame, in thread order (each band
 * from the top down, a band of columns column by column, its notes after the thread's columns,
 * standing with the band they follow). Gutter k's middle is the inset box's left plus k column
 * widths and k - 1/2 gutters, the column width (inner width less the gutters, over the columns)
 * taken once in layout units, floored; a line's column is the one nearest its column box's left,
 * and a column box wider than one and a half columns is a span band's. */
static litryn_result paint_frame_rules(paint_stream *t, const litryn_publishing_frame *f)
{
    if (!f->rule_box || f->columns < 2 || f->shaped || f->along)
    {
        return LITRYN_OK;
    }
    REQUIRE(f->rule_box <= t->model->frame_paint_count && f->columns);
    litryn_layout_unit v[LITRYN_PUBLISHING_FRAME_LENGTHS];
    for (size_t k = 0; k < LITRYN_PUBLISHING_FRAME_LENGTHS; ++k)
    {
        TRY(frame_unit(f->lengths[k], &v[k]));
    }
    const litryn_layout_unit inset = v[LITRYN_PUBLISHING_INSET],
                             gutter = v[LITRYN_PUBLISHING_GUTTER];
    const litryn_layout_unit left = v[LITRYN_PUBLISHING_X] + inset;
    const litryn_layout_unit width = v[LITRYN_PUBLISHING_WIDTH] - 2 * inset;
    const litryn_layout_unit columns = (litryn_layout_unit)f->columns;
    const litryn_layout_unit spread = width - (columns - 1) * gutter;
    if (spread <= 0 || v[LITRYN_PUBLISHING_HEIGHT] - 2 * inset <= 0)
    {
        return LITRYN_OK; /* No room for columns: no gutters to rule. */
    }
    const litryn_layout_unit column = spread / columns;
    litryn_native_scene *s = t->s;
    const litryn_native_scene_line *lines = s->lines.data;
    const child *children = s->children.data;
    unsigned held = 0;
    litryn_layout_unit top = 0, foot = 0;
    for (size_t k = t->before; k < s->lines.length; ++k)
    {
        TRY(charge(s, 1));
        const litryn_native_scene_ref ref = lines[k].owner;
        const litryn_text_display_view *d = &children[ref.story].display;
        const litryn_publishing_frame *at = &t->model->frames[d->line_frames[ref.local]];
        if (at->page != f->page || at->paint != f->paint)
        {
            break;
        }
        if (at != f || !d->line_boxes)
        {
            continue;
        }
        const litryn_line_box box = box_column(d, ref.local);
        if (2 * (box.right - box.left) > 3 * column)
        {
            TRY(paint_band_rules(t, f, left, column, gutter, held, top, foot));
            held = 0; /* A span band: the band of columns above it ends. */
            continue;
        }
        const litryn_layout_unit pitch = column + gutter;
        litryn_layout_unit index = pitch > 0 ? (box.left - left + pitch / 2) / pitch : 0;
        index = index < 0 ? 0 : index >= columns ? columns - 1 : index;
        const litryn_glyph_geometry_line *line = &d->lines[ref.local];
        const litryn_layout_unit line_foot = line->block_end - line->nudge[1];
        if (!held)
        {
            top = box.top;
            foot = line_foot;
        }
        top = box.top < top ? box.top : top;
        foot = line_foot > foot ? line_foot : foot;
        held |= 1u << index;
    }
    return paint_band_rules(t, f, left, column, gutter, held, top, foot);
}

/* Whether two lines lie in one column: its box, page and frame (not their order). */
static bool same_column(litryn_line_box a, litryn_line_box b)
{
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom &&
           a.page == b.page && a.frame == b.frame;
}

/* One part of a paragraph box (LANGUAGE §6), `rect` its left, top, right and bottom. A box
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
    /* Its corner, square where it breaks. */
    litryn_publishing_corner_part corner = box->parts.corner;
    litryn_publishing_part_view parts = litryn_publishing_parts_read(&box->parts);
    parts.corner = &corner;
    g.lengths[0] = unit_length(rect[0]);
    g.lengths[1] = unit_length(rect[1]);
    g.lengths[2] = unit_length(rect[2] - rect[0]);
    g.lengths[3] = unit_length(rect[3] - rect[1]);
    g.edges = box->edged ? 1 : 0;
    const size_t source = t->next_source++;
    if (!open_top && !open_bottom)
    {
        return paint_shape(t, &g, &parts, source, box->edged ? &box->edges : NULL);
    }
    for (size_t k = 0; k < 4; ++k)
    {
        if ((k < 2 && open_top) || (k >= 2 && open_bottom))
        {
            corner.corner.radius[k] = zero;
        }
    }
    bool rounded = false;
    for (size_t k = 0; k < 4; ++k)
    {
        rounded |= corner.corner.radius[k].absolute.numerator != 0;
    }
    if (box->edged || !rounded || !(g.paints & LITRYN_PUBLISHING_STROKED) || t->bend)
    {
        /* Its edges, the one line a stroke of one line is on each, less those where it breaks,
         * rounded where it closes (on a path always, so its gradient spans the whole box bent,
         * box_bend.bounds). */
        litryn_publishing_stroke_edges edges = {0};
        if (box->edged)
        {
            edges = box->edges;
        }
        else if (g.paints & LITRYN_PUBLISHING_STROKED)
        {
            litryn_publishing_stroke_edge one = {.line = parts.line->line};
            one.line.painted = true;
            one.line.rgb =
                (litryn_u32)(g.stroke_rgb[0] << 16 | g.stroke_rgb[1] << 8 | g.stroke_rgb[2]);
            one.line.ink = g.stroke_ink;
            one.line.gradient = parts.gradients->stroke;
            one.line.width = g.lengths[4];
            edges = (litryn_publishing_stroke_edges){.written = 0xf, .edge = {one, one, one, one}};
        }
        edges.written &= (unsigned char)~((open_top ? 1u : 0u) | (open_bottom ? 4u : 0u));
        bool stroked = false;
        for (size_t k = 0; k < 4; ++k)
        {
            stroked |= ((unsigned)edges.written >> k & 1u) && edges.edge[k].line.painted;
        }
        g.paints = (unsigned char)((g.paints & LITRYN_PUBLISHING_FILLED) |
                                   (stroked ? LITRYN_PUBLISHING_STROKED : 0u));
        g.edges = stroked ? 1 : 0;
        return g.paints ? paint_shape(t, &g, &parts, source, stroked ? &edges : NULL) : LITRYN_OK;
    }
    /* Rounded and stroked by one line, broken on one side: its fill rounded where it closes, its
     * stroke the outline open where it breaks, aligned against the part it closes. */
    litryn_publishing_graphic_box at;
    TRY(litryn_publishing_graphic_materialize(&g, &corner.corner, &at));
    litryn_text_svg_graphic fill = {.source = source,
                                    .page = t->page,
                                    .before_line = t->before,
                                    .left = at.left,
                                    .top = at.top,
                                    .right = at.right,
                                    .bottom = at.bottom};
    TRY(fill_paint(t, &g, &parts, &fill));
    TRY(litryn_path_rounded_rectangle_segments(0, 0, at.right - at.left, at.bottom - at.top,
                                               at.corner, fill.outline, &fill.outline_count));
    litryn_text_svg_graphic stroke = fill;
    stroke.outlined = true;
    stroke.stroke = at.stroke;
    memcpy(stroke.rgb, g.stroke_rgb, sizeof(stroke.rgb));
    stroke.ink = g.stroke_ink;
    TRY(litryn_path_rounded_open_segments(0, 0, at.right - at.left, at.bottom - at.top, at.corner,
                                          open_top, stroke.outline, &stroke.outline_count));
    TRY(line_style(t, &parts.line->line, &stroke));
    TRY(stroke_gradient(t, &parts.gradients->stroke, &stroke));
    return paint_stroke(t, &parts.line->line, &fill, (g.paints & LITRYN_PUBLISHING_FILLED) != 0,
                        &stroke);
}

/* A record of a paragraph box on a path (paint_bent_box), drawn in line space, bent onto the path
 * (litryn_glyph_geometry_path_outline) and kept for the scene's life
 * (litryn_native_scene.outlines): its outline, or its box when it holds none, held relative to the
 * bent outline's bounds, which become its own. A fill's gradient spans those bounds; a closed
 * stroke's spans them grown as its line paints (litryn_text_svg_stroke_span); an edge's run was
 * spanned over the whole box bent (box_bend.bounds, as t->edge_span) and is moved to its new
 * corner. */
static litryn_result bend_add(paint_stream *t, const litryn_text_svg_graphic *paint)
{
    litryn_native_scene *s = t->s;
    const box_bend *b = t->bend;
    REQUIRE(!paint->line && !paint->image.encoded && !paint->head);
    litryn_path_segment square[5];
    const litryn_path_segment *in = paint->path ? paint->path : paint->outline;
    size_t count = paint->path ? paint->path_count : paint->outline_count;
    if (!count)
    {
        TRY(litryn_path_rectangle_segments(0, 0, paint->right - paint->left,
                                           paint->bottom - paint->top, square));
        in = square;
        count = 5;
    }
    static const size_t points[] = {1, 1, 2, 3, 0};
    litryn_vector line = {0}, kept = {0};
    litryn_result r = litryn_vector_init(&line, s->allocator, sizeof(litryn_path_segment),
                                         _Alignof(litryn_path_segment));
    r = r == LITRYN_OK ? litryn_vector_init(&kept, s->allocator, sizeof(litryn_path_segment),
                                            _Alignof(litryn_path_segment))
                       : r;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        litryn_path_segment at = in[i];
        REQUIRE((unsigned)at.verb <= LITRYN_PATH_CLOSE);
        for (size_t k = 0; k < points[at.verb]; ++k)
        {
            at.x[k] += paint->left;
            at.y[k] += paint->top;
        }
        r = litryn_vector_append(&line, &at, 1);
    }
    r = r == LITRYN_OK
            ? litryn_glyph_geometry_path_outline(&b->path, b->chords, b->chord_count, b->left,
                                                 b->anchor, line.data, line.length, &kept)
            : r;
    int64_t extent[4] = {0};
    r = r == LITRYN_OK && !litryn_path_bounds(kept.data, kept.length, extent)
            ? LITRYN_ERROR_INVALID_ARGUMENT
            : r;
    litryn_text_svg_graphic bent = *paint;
    if (r == LITRYN_OK)
    {
        litryn_path_segment *p = kept.data;
        for (size_t i = 0; i < kept.length; ++i)
        {
            for (size_t k = 0; k < points[p[i].verb]; ++k)
            {
                p[i].x[k] -= extent[0];
                p[i].y[k] -= extent[1];
            }
        }
        bent.path = kept.data;
        bent.path_count = kept.length;
        bent.outline_count = 0;
        bent.left = extent[0];
        bent.top = extent[1];
        bent.right = extent[2];
        bent.bottom = extent[3];
        if (bent.gradient.count && bent.gradient.placed)
        {
            if (paint->outlined && in[count - 1].verb == LITRYN_PATH_CLOSE)
            {
                bent.gradient.placed = false;
                litryn_text_svg_stroke_span(&bent);
            }
            else
            {
                const int64_t dx = paint->left - bent.left, dy = paint->top - bent.top;
                bent.gradient.geometry[0] += dx;
                bent.gradient.geometry[1] += dy;
                if (!bent.gradient.radial)
                {
                    bent.gradient.geometry[2] += dx;
                    bent.gradient.geometry[3] += dy;
                }
            }
        }
        r = litryn_vector_reserve(&s->outlines, s->outlines.length + 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&s->outlines, &kept, 1); /* Reserved: it owns the segments now. */
        kept = (litryn_vector){0};
        t->bend = NULL;
        r = stream_add(t, &bent);
        t->bend = b;
    }
    litryn_vector_destroy(&kept);
    litryn_vector_destroy(&line);
    return r;
}

/* A paragraph box on a line bent onto a path (LANGUAGE §5, §6): the part `rect` of the line unbent,
 * from its run's first line's top to its last line's bottom widened by its insets, across its
 * column or its text, painted as on an upright line and each record bent onto the frame's path as
 * the line's glyphs are (bend_add): a ribbon of the line's depth along the path, its corners at its
 * two ends, its top and bottom edges the bent line's, its left and right the ribbon's ends; a box
 * broken across the frames of a thread is open where it breaks, as across columns. Stroked, it is
 * drawn by edge (paint_edges), so a gradient on its stroke spans the whole box bent. */
static litryn_result paint_bent_box(paint_stream *t, const litryn_paragraph_box *box,
                                    const litryn_layout_unit rect[4], bool open_top,
                                    bool open_bottom, size_t frame, litryn_layout_unit left,
                                    litryn_layout_unit anchor)
{
    litryn_native_scene *s = t->s;
    REQUIRE(t->publishing && !t->bend);
    box_bend b = {.left = left, .anchor = anchor};
    litryn_vector chords = {0}, whole = {0};
    litryn_result r = litryn_vector_init(&chords, s->allocator, sizeof(litryn_path_chord),
                                         _Alignof(litryn_path_chord));
    r = r == LITRYN_OK ? litryn_vector_init(&whole, s->allocator, sizeof(litryn_path_segment),
                                            _Alignof(litryn_path_segment))
                       : r;
    r = r == LITRYN_OK ? litryn_publishing_frame_path(t->publishing, frame, &chords, &b.path) : r;
    b.chords = chords.data;
    b.chord_count = chords.length;
    litryn_path_segment square[5];
    r = r == LITRYN_OK && rect[0] < rect[2] && rect[1] < rect[3]
            ? litryn_path_rectangle_segments(rect[0], rect[1], rect[2], rect[3], square)
            : r;
    if (r == LITRYN_OK && rect[0] < rect[2] && rect[1] < rect[3])
    {
        r = litryn_glyph_geometry_path_outline(&b.path, b.chords, b.chord_count, left, anchor,
                                               square, 5, &whole);
        r = r == LITRYN_OK && !litryn_path_bounds(whole.data, whole.length, b.bounds)
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : r;
        if (r == LITRYN_OK)
        {
            const litryn_layout_unit *span = t->edge_span;
            t->bend = &b;
            t->edge_span = b.bounds;
            r = paint_box_part(t, box, rect, open_top, open_bottom);
            t->bend = NULL;
            t->edge_span = span;
        }
    }
    litryn_vector_destroy(&whole);
    litryn_vector_destroy(&chords);
    return r;
}

/* A table's parts (LANGUAGE §8), from record `first` while they belong to display line `line`,
 * each a box painted as a frame's is. */
static litryn_result paint_table_records(paint_stream *t, const litryn_native_presentation *owner,
                                         size_t first, size_t line)
{
    const litryn_native_table_paint *records = owner->table_paints.data;
    const litryn_stop_table *graph = t->stops;
    t->stops = &owner->stops;
    litryn_result painted = LITRYN_OK;
    for (size_t r = first;
         painted == LITRYN_OK && r < owner->table_paints.length && records[r].line == line; ++r)
    {
        const bool spanned = records[r].span[0] < records[r].span[2];
        t->edge_span = spanned ? records[r].span : NULL;
        painted = records[r].box < owner->boxes.length
                      ? paint_box_part(
                            t, &((const litryn_paragraph_box *)owner->boxes.data)[records[r].box],
                            records[r].rect, false, false)
                      : LITRYN_ERROR_INVALID_ARGUMENT;
        t->edge_span = NULL;
    }
    t->stops = graph;
    return painted;
}

/* The paragraph boxes of the lines this layer paints (LANGUAGE §6): the scene's lines from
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
        /* Lanes paint their box across their column (litryn_text_display_view.line_columns); a
         * nudged line stands in it where layout placed it (box_column). */
        const litryn_line_box column = box_column(d, ref.local);
        litryn_layout_unit top = d->lines[ref.local].block_start - d->lines[ref.local].nudge[1];
        litryn_layout_unit bottom = d->lines[ref.local].block_end - d->lines[ref.local].nudge[1];
        size_t first = d->lines[ref.local].input_line, last = first;
        size_t e = k + 1;
        for (; e < s->lines.length; ++e)
        {
            const litryn_native_scene_ref next = lines[e].owner;
            if (next.story == ref.story && next.local < owner->line_apart.length &&
                ((const bool *)owner->line_apart.data)[next.local])
            {
                continue; /* Moved apart from the box, it stands in no part of it. */
            }
            if (next.story != ref.story || next.local >= owner->line_runs.length ||
                ((const size_t *)owner->line_runs.data)[next.local] != run ||
                !same_column(box_column(d, next.local), column))
            {
                break;
            }
            TRY(charge(s, 1));
            const litryn_glyph_geometry_line *line = &d->lines[next.local];
            const litryn_layout_unit line_top = line->block_start - line->nudge[1];
            const litryn_layout_unit line_bottom = line->block_end - line->nudge[1];
            top = line_top < top ? line_top : top;
            bottom = line_bottom > bottom ? line_bottom : bottom;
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
        /* On a path the column is the line unbent at the path's bounds (LITRYN_PUBLISHING_ALONG_
         * EXTENT), which nothing paints: its insets widen the line wherever it stands. */
        if (!open_top)
        {
            top = top - column.top > inset[0] || f->along ? top - inset[0] : column.top;
        }
        if (!open_bottom)
        {
            bottom =
                column.bottom - bottom > inset[2] || f->along ? bottom + inset[2] : column.bottom;
        }
        /* In a table's cell, the cell's content stands for the column, moved with its table's
         * nudge as the cell's own paint is (litryn_native_box_run.cell_left). */
        const bool in_cell = r->cell_left < r->cell_right;
        const litryn_layout_unit *nudge = d->lines[ref.local].nudge;
        const litryn_layout_unit left =
            in_cell ? column.left + r->cell_left + nudge[0] : column.left;
        const litryn_layout_unit right =
            in_cell ? column.left + r->cell_right + nudge[0] : column.right;
        if (in_cell)
        {
            top += nudge[1];
            bottom += nudge[1];
        }
        litryn_layout_unit rect[4] = {left, top, right, bottom};
        if (box->width_kind == 1 && r->text_left <= r->text_right)
        {
            rect[0] = column.left + r->text_left - inset[3] + (in_cell ? nudge[0] : 0);
            rect[2] = column.left + r->text_right + inset[1] + (in_cell ? nudge[0] : 0);
        }
        else if (box->width_kind == 2)
        {
            /* A length from the start edge: its right one where the part's first line is right
             * to left. */
            litryn_layout_unit width = 0;
            TRY(litryn_layout_from_length(box->width, &width));
            if (d->lines[ref.local].right_to_left)
            {
                rect[0] = right - width;
            }
            else
            {
                rect[2] = left + width;
            }
        }
        if (f->along && d->lines[ref.local].turned)
        {
            /* On a path: its anchor line, where its clusters' anchors stand (litryn_glyph_turn);
             * an empty line's is its baseline, as it has no face to move it by. */
            litryn_layout_unit anchor = d->lines[ref.local].baseline;
            const litryn_glyph_geometry_line *on = &d->lines[ref.local];
            for (size_t q = on->first_cluster; q < on->first_cluster + on->cluster_count; ++q)
            {
                TRY(charge(s, 1));
                const litryn_text_display_page_records *pr = litryn_text_display_page_of(d, q, 0);
                const litryn_text_display_cluster cl =
                    litryn_text_display_page_cluster(pr, q - pr->first_cluster);
                litryn_glyph_turn turn;
                if (litryn_text_display_cluster_turn(pr, &cl, &turn))
                {
                    anchor = turn.anchor[1];
                    break;
                }
            }
            const litryn_stop_table *graph = t->stops;
            t->stops = &owner->stops;
            const litryn_result painted =
                paint_bent_box(t, box, rect, open_top, open_bottom, d->line_frames[ref.local],
                               column.left, anchor);
            t->stops = graph;
            TRY(painted);
        }
        else
        {
            const litryn_stop_table *graph = t->stops;
            t->stops = &owner->stops;
            const litryn_result painted = paint_box_part(t, box, rect, open_top, open_bottom);
            t->stops = graph;
            TRY(painted);
        }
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
static bool group_shaded(const litryn_publishing_view *model, const litryn_publishing_node *node)
{
    const litryn_publishing_effect *e = litryn_publishing_node_effect(model, node);
    const int64_t *b = e->shade_bounds;
    return litryn_publishing_effect_shaded(e) &&
           (b[0] || b[1] || b[2] || b[3] || e->shade_paint_bounds || e->shade_device);
}

/* Open a group's scope, defining its mask first. A neutral group opens nothing. A shaded group
 * (LANGUAGE §5: effects after the transform, before opacity and blend) opens two: an outer one
 * with its opacity and blend, then its shadow's and glow's image records, filled when its content
 * is known (close_group), then the inner one with its transform, clip and fit. */
static litryn_result open_group(paint_stream *t, const litryn_publishing_node *node, unsigned depth)
{
    const litryn_publishing_view *model = t->model;
    const litryn_publishing_effect *e = litryn_publishing_node_effect(model, node);
    litryn_text_svg_scope scope = {.blend = e->blend};
    scope.matrix = e->matrix;
    scope.opacity = e->has_opacity ? e->opacity_fixed : LITRYN_AFFINE_ONE;
    const bool shaded = group_shaded(model, node);
    if (shaded && t->shading)
    {
        /* A shaded group inside another: the outer one's state waits (close_group). */
        REQUIRE(t->outer_count < sizeof(t->outer) / sizeof(t->outer[0]));
        shade_level *held = &t->outer[t->outer_count++];
        memcpy(held->images, t->shade_images, sizeof(held->images));
        held->inner = t->shade_inner;
        held->effect = t->shade_effect;
        held->device = t->shade_device;
        held->map = t->shade_map;
        held->refused = t->shade_refused;
    }
    if (shaded)
    {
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
    /* A shaded group's content starts at its own mask's definition, else at its inner scope. */
    t->shade_inner = shaded ? t->s->graphics.length : t->shade_inner;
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
    TRY(stream_op(t, LITRYN_TEXT_SVG_OPEN, &scope));
    if (e->fit == LITRYN_PUBLISHING_FIT_NONE)
    {
        return LITRYN_OK;
    }
    /* Its children fitted into its box: inside the clip and mask, which are in the box's
     * coordinates (LANGUAGE §5). */
    const litryn_text_svg_scope fit = {.matrix = e->fit_matrix, .opacity = LITRYN_AFFINE_ONE};
    return stream_op(t, LITRYN_TEXT_SVG_OPEN, &fit);
}

/* A stroke as the raster reads it (effect_raster.h): its line, its outline (a line's two ends, made
 * in `boxes`), and an aligned one twice as wide inside a scope clipped to its outline (inside,
 * non-zero) or to the room around it without it (outside, even-odd), as the writers clip it. */
static litryn_result shade_stroke(const litryn_text_svg_graphic *g, litryn_affine map,
                                  litryn_vector *items, litryn_vector *boxes)
{
    litryn_effect_item it = {.op = LITRYN_EFFECT_STROKE,
                             .matrix = map,
                             .width = g->align ? 2 * g->stroke : g->stroke,
                             .miter = g->miter ? g->miter : INT64_C(4) << 32,
                             .cap = g->cap,
                             .join = g->join,
                             .dash_count = g->dash_count,
                             .dash = g->dash};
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
    size_t stroke_segments; /* The stroked glyphs' outlines mapped onto their lines (text_items). */
    litryn_vector decoded;  /* shade_pixels: inner effects' pixels, decoded for this raster. */
} shade_text;

typedef struct shade_pixels
{
    unsigned char *rgba;
    size_t bytes;
} shade_pixels;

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
    const shade_pixels *decoded = x->decoded.data;
    for (size_t i = 0; i < x->decoded.length; ++i)
    {
        litryn_deallocate(s->allocator, decoded[i].rgba, decoded[i].bytes, 1);
    }
    litryn_vector_destroy(&x->decoded);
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

/* Lines [from, to) as the raster will read them: every outline read and every rule's outline's
 * segments counted (`rules`). Their figures and objects are records of the group's by now
 * (shade_figures). */
static litryn_result text_prepare(paint_stream *t, shade_text *x, size_t from, size_t to,
                                  size_t *rules)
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
                /* A text-stroke strokes this use's outline as set on its line. */
                REQUIRE(entry->count <= SIZE_MAX - x->stroke_segments);
                x->stroke_segments += style->stroke_width > 0 ? entry->count : 0;
            }
        }
        for (size_t k = 0; k < d->rule_count; ++k)
        {
            if (d->rules[k].page == gl->page && d->rules[k].line == lines[l].owner.local)
            {
                size_t segments = 0;
                TRY(litryn_text_svg_rule_segments(x->readers[lines[l].owner.story], &d->rules[k],
                                                  &segments));
                REQUIRE(segments <= SIZE_MAX - *rules);
                *rules += segments;
            }
        }
    }
    return LITRYN_OK;
}

/* A text-stroke as the writers draw it (LANGUAGE §5): the glyph's outline mapped onto its line
 * by the map that sets it (each point exactly, kept in `boxes` within its reservation), stroked
 * there by a round pen `stroke_width` wide whatever the glyph's own scale or turn, joined by
 * `stroke_join` with a miter limit of 4, its subpaths closed, then mapped by `map`. */
static litryn_result glyph_stroke(const litryn_effect_item *fill, const litryn_affine *set,
                                  const litryn_affine *map, const litryn_text_draw_style *style,
                                  litryn_vector *boxes, litryn_vector *items)
{
    static const size_t points[] = {1, 1, 2, 3, 0};
    const size_t first = boxes->length;
    for (size_t k = 0; k < fill->count; ++k)
    {
        litryn_path_segment seg = {.verb = fill->path[k].verb};
        REQUIRE((unsigned)seg.verb <= LITRYN_PATH_CLOSE);
        for (size_t q = 0; q < points[seg.verb]; ++q)
        {
            TRY(litryn_affine_apply(set, fill->path[k].x[q], fill->path[k].y[q], &seg.x[q],
                                    &seg.y[q]));
            REQUIRE(seg.x[q] > -(INT64_C(1) << 60) && seg.x[q] < (INT64_C(1) << 60) &&
                    seg.y[q] > -(INT64_C(1) << 60) && seg.y[q] < (INT64_C(1) << 60));
        }
        REQUIRE(boxes->length < boxes->capacity);
        TRY(litryn_vector_append(boxes, &seg, 1)); /* Within its reservation: it never moves. */
    }
    const litryn_effect_item it = {.op = LITRYN_EFFECT_STROKE,
                                   .matrix = *map,
                                   .path = (const litryn_path_segment *)boxes->data + first,
                                   .count = fill->count,
                                   .width = style->stroke_width,
                                   .miter = INT64_C(4) << 32,
                                   .join = style->stroke_join == LITRYN_LINE_JOIN_ROUND   ? 1
                                           : style->stroke_join == LITRYN_LINE_JOIN_BEVEL ? 2
                                                                                          : 0};
    return litryn_vector_append(items, &it, 1);
}

/* Line l's glyphs, each its outline through the map that sets it and a text-stroke's pen around
 * it, then its rules' boxes, at `map`. */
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
        int64_t axes[4];
        litryn_result mapped = LITRYN_OK;
        const bool turned = litryn_text_draw_style_matrix(style, axes, &mapped);
        TRY(mapped);
        TRY(litryn_effect_glyph_map(style->materialized_size, style->units_per_em,
                                    g->horizontal_scale_numerator, g->horizontal_scale_denominator,
                                    turned ? axes : NULL, g->inline_origin, g->block_origin, &set));
        litryn_effect_item it = {.op = LITRYN_EFFECT_FILL,
                                 .path = (const litryn_path_segment *)x->glyphs.data + entry->first,
                                 .count = entry->count,
                                 .glyph_namespace = d->resource_namespace,
                                 .glyph_face = draw.geometry.face.value,
                                 .glyph = draw.geometry.glyph};
        TRY(litryn_affine_multiply(map, &set, &it.matrix));
        TRY(litryn_vector_append(items, &it, 1));
        if (style->stroke_width > 0)
        {
            TRY(glyph_stroke(&it, &set, map, style, boxes, items));
        }
    }
    for (size_t k = 0; k < d->rule_count; ++k)
    {
        if (d->rules[k].page != gl->page || d->rules[k].line != lines[l].owner.local)
        {
            continue;
        }
        /* Its box, or a bent rule's outline on a path, as the writers fill it; within its
         * reservation, so it never moves. */
        const size_t first = boxes->length;
        TRY(litryn_text_svg_rule_outline(x->readers[lines[l].owner.story], &d->rules[k], boxes));
        if (boxes->length == first)
        {
            continue; /* A bent rule's piece drawn with the first piece's outline. */
        }
        const litryn_effect_item it = {.op = LITRYN_EFFECT_FILL,
                                       .matrix = *map,
                                       .path = (const litryn_path_segment *)boxes->data + first,
                                       .count = boxes->length - first};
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
    size_t rules = 0; /* Their outlines' segments. */
    for (size_t l = x->from; l < x->to; ++l)
    {
        const litryn_text_display_view *d;
        const litryn_glyph_geometry_line *gl = scene_line(s, l, &d);
        for (size_t k = 0; k < d->rule_count; ++k)
        {
            if (d->rules[k].page == gl->page && d->rules[k].line == lines[l].owner.local)
            {
                size_t segments = 0;
                TRY(litryn_text_svg_rule_segments(x->readers[lines[l].owner.story], &d->rules[k],
                                                  &segments));
                REQUIRE(segments <= SIZE_MAX - rules);
                rules += segments;
            }
        }
    }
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
    /* Reserved once: rules' and strokes' items point into it. */
    REQUIRE(x->stroke_segments <= SIZE_MAX - rules);
    r = r == LITRYN_OK ? litryn_vector_reserve_exact(&boxes, rules + x->stroke_segments) : r;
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
            REQUIRE((it->op == LITRYN_EFFECT_FILL || it->op == LITRYN_EFFECT_STROKE) && !it->dx &&
                    !it->dy);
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
            /* A text-stroke's copy strokes the same outline with the same pen. */
            const bool stroke = it->op == LITRYN_EFFECT_STROKE;
            const litryn_text_svg_graphic copy = {.op = LITRYN_TEXT_SVG_PAINT,
                                                  .page = t->page,
                                                  .before_line = l,
                                                  .left = box[0],
                                                  .top = box[1],
                                                  .right = box[2],
                                                  .bottom = box[3],
                                                  .path = held,
                                                  .path_count = it->count,
                                                  .outlined = stroke,
                                                  .stroke = stroke ? it->width : 0,
                                                  .join = stroke ? it->join : 0,
                                                  .miter = stroke ? it->miter : 0};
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

/* Whether an image record covers by its alpha: a PNG that can be transparent (its header has an
 * alpha channel or a tRNS chunk), or a TIFF that is somewhere not opaque. */
static bool image_alpha_covers(const litryn_text_svg_graphic *g)
{
    litryn_png_header header = {0};
    return g->image.encoded &&
           ((g->image.format == LITRYN_TEXT_SVG_PNG &&
             litryn_png_header_read(g->image.encoded, g->image.bytes, &header) == LITRYN_OK &&
             header.transparent) ||
            (g->image.format == LITRYN_TEXT_SVG_TIFF && !g->image.opaque));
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
        TRY(text_prepare(t, x, line, last, &rules));
        REQUIRE(rules <= SIZE_MAX - room && x->stroke_segments <= SIZE_MAX - room - rules);
        room += rules + x->stroke_segments;
    }
    /* Reserved once: items point into it. */
    TRY(litryn_vector_reserve_exact(boxes, room));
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
        if (g->op == LITRYN_TEXT_SVG_PAINT && g->image.encoded &&
            g->image.format == LITRYN_TEXT_SVG_PDF)
        {
            /* A placed PDF page, whose content this does not read: only an object in the text
             * brings one here. */
            return effect_refused(t, shade_at(e), LITRYN_PUBLISHING_HINT_EFFECT_CONTENT);
        }
        if (g->op == LITRYN_TEXT_SVG_MASK_OPEN)
        {
            /* A mask's body paints in the coordinates of the scope it masks, the OPEN right after
             * its close: its alpha is that scope's mask. */
            size_t close = i + 1;
            for (size_t nested = 0; close < end; ++close)
            {
                const unsigned op = records[close].op;
                nested += op == LITRYN_TEXT_SVG_MASK_OPEN || op == LITRYN_TEXT_SVG_OPEN;
                if ((op == LITRYN_TEXT_SVG_MASK_CLOSE || op == LITRYN_TEXT_SVG_CLOSE) && !nested--)
                {
                    break;
                }
            }
            REQUIRE(close + 1 < end && records[close].op == LITRYN_TEXT_SVG_MASK_CLOSE &&
                    records[close + 1].op == LITRYN_TEXT_SVG_OPEN &&
                    records[close + 1].scope.mask == g->source + 1);
            REQUIRE(depth + 1 < sizeof(maps) / sizeof(maps[0]));
            TRY(litryn_affine_multiply(&maps[depth], &records[close + 1].scope.matrix,
                                       &maps[depth + 1]));
            ++depth;
            it = (litryn_effect_item){.op = LITRYN_EFFECT_MASK};
            TRY(litryn_vector_append(items, &it, 1));
            continue;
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
                                      .masked = g->scope.mask != 0,
                                      .opacity = g->scope.opacity};
            TRY(litryn_vector_append(items, &it, 1));
            continue;
        }
        if (g->op == LITRYN_TEXT_SVG_CLOSE || g->op == LITRYN_TEXT_SVG_MASK_CLOSE)
        {
            REQUIRE(depth);
            --depth;
            it = (litryn_effect_item){.op = LITRYN_EFFECT_CLOSE};
            TRY(litryn_vector_append(items, &it, 1));
            continue;
        }
        REQUIRE(g->op == LITRYN_TEXT_SVG_PAINT);
        if (g->image.encoded && g->image.format == LITRYN_TEXT_SVG_DRAWING)
        {
            continue; /* A placed SVG's place: its drawing is the records after it. */
        }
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
        if (image_alpha_covers(g))
        {
            /* A PNG that can be transparent, or a TIFF that is: its alpha, the samples the PDF's
             * soft mask holds, decoded for the effect and kept with its file. */
            const unsigned char *rgba = g->image.rgba;
            size_t pixel_bytes = g->image.pixel_bytes;
            if (!rgba && g->image.interpolate)
            {
                /* An inner effect's pixels: its PNG decoded, kept until this raster is done. */
                shade_pixels decoded = {0};
                const litryn_effect_pixels png = {.png = (unsigned char *)g->image.encoded,
                                                  .png_bytes = g->image.bytes};
                TRY(litryn_vector_reserve(&x->decoded, x->decoded.length + 1));
                TRY(litryn_effect_pixels_decode(s->allocator, &png, g->image.width, g->image.height,
                                                &decoded.rgba));
                decoded.bytes = (size_t)g->image.width * g->image.height * 4; /* It fit. */
                TRY(litryn_vector_append(&x->decoded, &decoded, 1));          /* Reserved. */
                rgba = decoded.rgba;
                pixel_bytes = decoded.bytes;
            }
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
            REQUIRE(rgba && pixel_bytes == (size_t)g->image.width * g->image.height * 4);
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
    c->bytes -= e->block->pixels.png_bytes;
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
 * rule, clip, opacity and outline, then the grid, the paint and the opacity. A glyph's outline is
 * its identity (litryn_effect_item.glyph_namespace, face and glyph), a few words where its
 * segments would be hundreds: its namespace names its font's bytes for the cache's owner's life,
 * since the session issues each font set its own and never reuses one. */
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
                                it->masked,
                                it->opacity,
                                (int64_t)it->count,
                                it->width,
                                it->miter,
                                it->cap,
                                it->join,
                                (int64_t)it->dash_count,
                                it->glyph_namespace != 0};
        TRY(key_words(key, head, sizeof(head) / sizeof(head[0])));
        TRY(key_words(key, it->dash, it->dash_count));
        if (it->glyph_namespace)
        {
            const int64_t glyph[] = {(int64_t)it->glyph_namespace, (int64_t)it->glyph_face,
                                     it->glyph};
            TRY(key_words(key, glyph, sizeof(glyph) / sizeof(glyph[0])));
            continue;
        }
        if (it->op == LITRYN_EFFECT_IMAGE)
        {
            /* An image by its file, its size, its orientation and its place: every field the
             * raster reads, though the file's bytes decide the rest. */
            const int64_t image[] = {it->pixel_width, it->pixel_height, it->orientation,
                                     it->place[0],    it->place[1],     it->place[2],
                                     it->place[3]};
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
                                  !memcmp(cold.png, kept->png, cold.png_bytes);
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
        const size_t bytes = b->pixels.png_bytes;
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

/* How many records a hard copy makes of record g (shade_vector), `body` inside a mask's body:
 * there one, as it is; a placed SVG's place none (its drawing is the records after it); an image
 * that covers by its alpha six (its rectangle in the paint through a mask of the image itself);
 * anything else one. */
static size_t copy_count(const litryn_text_svg_graphic *g, bool body)
{
    if (body || g->op != LITRYN_TEXT_SVG_PAINT || !g->image.encoded)
    {
        return 1;
    }
    return g->image.format == LITRYN_TEXT_SVG_DRAWING ? 0 : image_alpha_covers(g) ? 6 : 1;
}

/* Track a mask's body through records: `depth` the scopes and definitions open, `body` the depth of
 * the outermost definition open, or zero. Returns whether g stands inside a body (its definition's
 * own MASK_OPEN and MASK_CLOSE included). */
static bool body_step(const litryn_text_svg_graphic *g, size_t *depth, size_t *body)
{
    if (g->op == LITRYN_TEXT_SVG_OPEN || g->op == LITRYN_TEXT_SVG_MASK_OPEN)
    {
        ++*depth;
        *body = !*body && g->op == LITRYN_TEXT_SVG_MASK_OPEN ? *depth : *body;
        return *body != 0;
    }
    if (g->op == LITRYN_TEXT_SVG_CLOSE || g->op == LITRYN_TEXT_SVG_MASK_CLOSE)
    {
        const bool inside = *body != 0;
        *body = *body == *depth ? 0 : *body;
        --*depth;
        return inside;
    }
    return *body != 0;
}

static litryn_result shade_copies(paint_stream *, size_t, const litryn_publishing_shade *,
                                  const litryn_vector *, size_t, unsigned *, size_t);

/* A hard shade (blur 0) as vector, exactly: the image record open_group left at `slot` becomes a
 * scope moved by the shade's offset at its opacity, holding a copy of the group's content as
 * painted (from its inner scope, or its own mask's definition, on), each fill and stroke in the
 * shade's paint (its ink, of any space), each opaque image the rectangle of what shows of it, an
 * image that covers by its alpha that rectangle in the paint through a mask of the image itself,
 * each scope's clip, opacity and transform kept and its blend dropped (a blend changes colour,
 * never alpha), each mask's definition copied as it is under an ordinal of its own (a mask reads
 * alpha alone), and the text of its frames' lines (`text`, text_copies) after every record that
 * precedes each line, as the raster reads it. One flat colour through the same scopes and masks is
 * the content's coverage, the raster's own formula without the blur. Every copy stands before the
 * group's own lines, as its slot does, so no line of the group paints inside it, and no copy is a
 * figure. Every later record moves along; each copy that paints takes a source of its own, so
 * nothing selects it as the object. */
static litryn_result shade_vector(paint_stream *t, size_t slot,
                                  const litryn_publishing_shade *shade, const litryn_vector *text)
{
    litryn_native_scene *s = t->s;
    const size_t first = t->shade_inner, end = s->graphics.length;
    REQUIRE(slot < first && first < end);
    /* The copies, the text's among them, then the scope's close. */
    size_t added = text->length + 1, depth = 0, body = 0, defined = 0;
    for (size_t i = first; i < end; ++i)
    {
        const litryn_text_svg_graphic *g = &((const litryn_text_svg_graphic *)s->graphics.data)[i];
        const size_t n = copy_count(g, body_step(g, &depth, &body));
        REQUIRE(added <= SIZE_MAX - n);
        added += n;
        defined =
            g->op == LITRYN_TEXT_SVG_MASK_OPEN && g->source >= defined ? g->source + 1 : defined;
    }
    REQUIRE(!depth && !body);
    /* Each mask defined in the content, by its ordinal, and its copy's. */
    litryn_vector renaming;
    TRY(litryn_vector_init(&renaming, s->allocator, sizeof(unsigned), _Alignof(unsigned)));
    litryn_result r = litryn_vector_reserve(&renaming, defined);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&renaming);
        return r;
    }
    unsigned *renamed = renaming.data;
    if (defined)
    {
        memset(renamed, 0, defined * sizeof(*renamed));
    }
    r = shade_copies(t, slot, shade, text, added, renamed, defined);
    litryn_vector_destroy(&renaming);
    return r;
}

/* shade_vector's copies, `added` records, each mask defined in the content renamed in `renamed`
 * (`defined` entries, by its ordinal less one). */
static litryn_result shade_copies(paint_stream *t, size_t slot,
                                  const litryn_publishing_shade *shade, const litryn_vector *text,
                                  size_t added, unsigned *renamed, size_t defined)
{
    litryn_native_scene *s = t->s;
    const size_t first = t->shade_inner, end = s->graphics.length;
    const litryn_text_svg_graphic *letters = text->data;
    size_t depth = 0, body = 0;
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
    const litryn_text_svg_graphic base = {
        .page = waiting.page, .before_line = waiting.before_line, .omitted = waiting.omitted};
    size_t letter = 0, at = slot + 1;
    for (size_t i = 0; i < end - first; ++i)
    {
        litryn_text_svg_graphic copy = all[from + i];
        const bool inside = body_step(&copy, &depth, &body);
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
        const size_t n = copy_count(&copy, inside);
        if (!n)
        {
            continue;
        }
        if (copy.op == LITRYN_TEXT_SVG_MASK_OPEN)
        {
            REQUIRE(copy.source < defined && t->masks < UINT_MAX);
            renamed[copy.source] = ++t->masks;
            copy.source = t->masks - 1; /* Its ordinal until the page's records are in order. */
        }
        else if (copy.op == LITRYN_TEXT_SVG_OPEN)
        {
            REQUIRE(!copy.scope.mask ||
                    (copy.scope.mask <= defined && renamed[copy.scope.mask - 1]));
            copy.scope.mask = copy.scope.mask ? renamed[copy.scope.mask - 1] : 0;
            copy.scope.figure = copy.scope.figure_story = 0;
            memset(copy.scope.figure_story_id, 0, sizeof(copy.scope.figure_story_id));
            if (!inside)
            {
                copy.scope.blend = LITRYN_PUBLISHING_BLEND_NORMAL;
                copy.scope.isolated = false;
            }
        }
        else if (copy.op == LITRYN_TEXT_SVG_PAINT)
        {
            copy.source = t->next_source++;
        }
        copy.before_line = waiting.before_line;
        copy.figure = false;
        copy.omitted = waiting.omitted;
        if (inside || copy.op != LITRYN_TEXT_SVG_PAINT)
        {
            all[at++] = copy; /* A mask's body, a scope or a definition: as it is. */
            continue;
        }
        litryn_text_svg_graphic fill = copy;
        if (copy.image.encoded)
        {
            /* What shows of an image: its window over its rectangle. */
            const litryn_text_svg_image *im = &copy.image;
            int64_t r[4];
            for (size_t k = 0; k < 2; ++k)
            {
                r[k] = im->clip[k] > im->image[k] ? im->clip[k] : im->image[k];
                r[k + 2] = im->clip[k + 2] < im->image[k + 2] ? im->clip[k + 2] : im->image[k + 2];
            }
            fill.image = (litryn_text_svg_image){0};
            fill.left = r[0];
            fill.top = r[1];
            fill.right = r[2] > r[0] ? r[2] : r[0];
            fill.bottom = r[3] > r[1] ? r[3] : r[1];
            fill.path = NULL;
            fill.path_count = fill.outline_count = 0;
        }
        memcpy(fill.rgb, shade->rgb, sizeof(fill.rgb));
        fill.ink = shade->ink;
        fill.gradient = (litryn_text_svg_gradient){0};
        fill.overprint = false;
        if (n == 1)
        {
            all[at++] = fill;
            continue;
        }
        /* An image that covers by its alpha: the rectangle in the paint through a mask of the
         * image itself, as a blurred shade's ink paints through its pixels (slot_inked). */
        REQUIRE(n == 6 && t->masks < UINT_MAX);
        const unsigned mask = ++t->masks;
        all[at] = base;
        all[at].op = LITRYN_TEXT_SVG_MASK_OPEN;
        all[at++].source = mask - 1;
        all[at++] = copy;
        all[at] = base;
        all[at++].op = LITRYN_TEXT_SVG_MASK_CLOSE;
        all[at] = base;
        all[at].op = LITRYN_TEXT_SVG_OPEN;
        all[at++].scope = (litryn_text_svg_scope){.matrix = litryn_affine_identity(),
                                                  .opacity = LITRYN_AFFINE_ONE,
                                                  .mask = mask,
                                                  .ink_group = true};
        fill.source = t->next_source++;
        all[at++] = fill;
        all[at] = base;
        all[at++].op = LITRYN_TEXT_SVG_CLOSE;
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
    size_t depth = 0, body = 0; /* body: the depth of the outermost mask's body open, or 0. */
    for (size_t i = 0; i < items->length; ++i)
    {
        const litryn_effect_item *it = &all[i];
        if (it->op == LITRYN_EFFECT_OPEN || it->op == LITRYN_EFFECT_MASK)
        {
            ++depth;
            body = !body && it->op == LITRYN_EFFECT_MASK ? depth : body;
            continue; /* A clip and a mask only take away. */
        }
        if (it->op == LITRYN_EFFECT_CLOSE)
        {
            body = body == depth ? 0 : body;
            --depth;
            continue;
        }
        if (body)
        {
            continue; /* A mask's body paints nothing itself. */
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
    TRY(record_gradient(t, &shade->gradient, &fill.gradient));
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
    const litryn_publishing_effect *e = litryn_publishing_node_effect(t->model, node);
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
    r = r == LITRYN_OK ? litryn_vector_init(&text.decoded, s->allocator, sizeof(shade_pixels),
                                            _Alignof(shade_pixels))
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
    if (r == LITRYN_OK && (e->shade_paint_bounds || t->shade_device))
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
        if (r == LITRYN_ERROR_LIMIT)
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
            /* The raster's arithmetic, not the document's memory (`limited`): a dash too short to
             * follow (LITRYN_EFFECT_CUTS), geometry beyond the grid's reach. */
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
        /* Its PNG alone: a reader of pixels decodes them (pixels_acquire, shade_items). */
        g->image.encoded = px.png;
        g->image.bytes = px.png_bytes;
        g->image.rgba = NULL;
        g->image.pixel_bytes = 0;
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
    const litryn_publishing_effect *e = litryn_publishing_node_effect(t->model, node);
    if (group_shaded(t->model, node))
    {
        TRY(shade_figures(t));
    }
    if (e->fit != LITRYN_PUBLISHING_FIT_NONE)
    {
        TRY(stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL));
    }
    TRY(stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL));
    if (!group_shaded(t->model, node))
    {
        return LITRYN_OK;
    }
    TRY(shade_paint(t, node));
    t->shading = t->outer_count != 0;
    if (t->outer_count)
    {
        const shade_level *held = &t->outer[--t->outer_count];
        memcpy(t->shade_images, held->images, sizeof(held->images));
        t->shade_inner = held->inner;
        t->shade_effect = held->effect;
        t->shade_device = held->device;
        t->shade_map = held->map;
        t->shade_refused = held->refused;
    }
    if (e->has_feather)
    {
        TRY(stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL));
    }
    return stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL);
}

/* A neutral group opens nothing. */
static bool group_has_scope(const litryn_publishing_view *model, const litryn_publishing_node *node)
{
    return !litryn_publishing_effect_is_neutral(litryn_publishing_node_effect(model, node));
}

/* A leaf with effects paints as the single child of a group with those effects, so the two cannot
 * differ; a neutral leaf opens nothing. */
static litryn_result leaf_open(paint_stream *t, const litryn_publishing_node *node, unsigned depth)
{
    return group_has_scope(t->model, node) ? open_group(t, node, depth) : LITRYN_OK;
}

static litryn_result leaf_close(paint_stream *t, const litryn_publishing_node *node)
{
    return group_has_scope(t->model, node) ? close_group(t, node) : LITRYN_OK;
}

/* A decoration's own box for a leaf of its artwork with `area:`, on a page of side `side`. */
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
/* The side of the page being painted (LANGUAGE §7), which picks a decoration's box by side. */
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
            if (group_has_scope(model, node))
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
            const litryn_publishing_part_view parts =
                litryn_publishing_graphic_parts(model, &local);
            TRY(leaf_open(t, node, depth));
            TRY(paint_shape(t, &local, &parts, t->next_source++, NULL));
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
                /* Its box and its paint as this use's inputs give them (placed_graphic). */
                REQUIRE(item->paint_box <= model->frame_paint_count);
                litryn_publishing_graphic local = model->frame_paints[item->paint_box - 1];
                memcpy(local.lengths, item->lengths, sizeof(item->lengths));
                placed_graphic(model, placement, node, stream_side(t), &local);
                const litryn_publishing_part_view parts =
                    litryn_publishing_graphic_parts(model, &local);
                /* Stamped with the frame of its text row, so Layers' Hide takes it with that
                 * text (litryn_text_svg_graphic.frame). */
                const size_t outer = t->frame;
                t->frame = artwork_frame(t, placement, at);
                const litryn_result painted =
                    local.paints & (LITRYN_PUBLISHING_FILLED | LITRYN_PUBLISHING_STROKED)
                        ? paint_shape(t, &local, &parts, t->next_source++, NULL)
                        : LITRYN_OK;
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

/* Where a figure's or an object's box stands in its line's coordinates: its top left (x, y), and
 * the turn of a turned table cell applied after (identity upright). An object paragraph's box
 * stands at its line's top; an inline object's on its baseline where its cluster starts, a margin
 * note's beside its anchor line (LANGUAGE §5); each moved by its nudge from there. Paint
 * (figure_paint) and the places of an artwork's text there (collect_text_places) read it alike. */
static litryn_result figure_origin(const litryn_native_figure *figure,
                                   const litryn_glyph_geometry_line *line,
                                   litryn_layout_unit *out_x, litryn_layout_unit *out_y,
                                   litryn_affine *out_turn)
{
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
    if (figure->stands)
    {
        x = figure->stand_x; /* With a wrap, where its anchor stands it (stand_place). */
        y = figure->stand_y;
    }
    /* Its nudge, from there (LANGUAGE §5); in a turned cell, turned with its line. */
    if ((figure->nudge[0] > 0 && x > INT64_MAX - figure->nudge[0]) ||
        (figure->nudge[0] < 0 && x < INT64_MIN - figure->nudge[0]) ||
        (figure->nudge[1] > 0 && y > INT64_MAX - figure->nudge[1]) ||
        (figure->nudge[1] < 0 && y < INT64_MIN - figure->nudge[1]))
    {
        return LITRYN_ERROR_LIMIT;
    }
    x += figure->nudge[0];
    y += figure->nudge[1];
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
    *out_x = x;
    *out_y = y;
    *out_turn = turn;
    return LITRYN_OK;
}

/* A figure's place for its artwork's text (litryn_publishing_text_place), when it shows a use of
 * an artwork holding text written in text (a `used` owner): in `host`'s parent's coordinates, the
 * host frame's own scope then the figure's place, as figure_paint opens them. *found false for
 * any other figure. */
static litryn_result text_place_of(const litryn_publishing_view *model,
                                   const litryn_native_figure *figure,
                                   const litryn_glyph_geometry_line *line, size_t host, size_t page,
                                   litryn_publishing_text_place *out, bool *found)
{
    *found = false;
    if (!figure->artwork || !model->text_uses)
    {
        return LITRYN_OK;
    }
    size_t owner = SIZE_MAX;
    for (size_t i = 0; i < model->owner_count && owner == SIZE_MAX; ++i)
    {
        owner = litryn_publishing_artwork_is(&model->owners[i], figure->resource) ? i : owner;
    }
    REQUIRE(owner != SIZE_MAX);
    const litryn_publishing_owner *o = &model->owners[owner];
    if (!o->used || o->first >= o->end || o->first >= model->node_count ||
        model->nodes[o->first].kind != LITRYN_PUBLISHING_NODE_INSTANCE)
    {
        return LITRYN_OK;
    }
    const size_t placement = model->nodes[o->first].object;
    REQUIRE(placement < model->placement_count);
    const size_t artwork = model->placements[placement].artwork;
    bool text = false;
    for (size_t at = artwork < model->owner_count ? model->owners[artwork].first : 0;
         artwork < model->owner_count && at < model->owners[artwork].end && !text; ++at)
    {
        text = model->nodes[at].kind == LITRYN_PUBLISHING_NODE_TEXT;
    }
    if (!text)
    {
        return LITRYN_OK;
    }
    /* Text repeated by a use holds none (the graph refuses it there, text_uses). */
    REQUIRE(host < model->frame_count && !model->frames[host].instance);
    litryn_layout_unit x, y;
    litryn_affine turn;
    TRY(figure_origin(figure, line, &x, &y, &turn));
    litryn_affine placed = litryn_affine_identity();
    placed.e = x;
    placed.f = y;
    litryn_affine local;
    TRY(litryn_affine_multiply(&turn, &placed, &local));
    /* The host's own scope, which its lines and this figure's paint stand inside. */
    const size_t node = model->frames[host].node;
    litryn_affine scope = litryn_affine_identity();
    if (node < model->node_count && group_has_scope(model, &model->nodes[node]))
    {
        scope = litryn_publishing_node_effect(model, &model->nodes[node])->matrix;
    }
    *out = (litryn_publishing_text_place){.placement = placement, .page = page, .frame = host};
    TRY(litryn_affine_multiply(&scope, &local, &out->matrix));
    *found = true;
    return LITRYN_OK;
}

/* The places of every copy of a use of an artwork holding text written in text (text_place_of):
 * each story's figures in its line order, then those its table's repeated rows paint again, as
 * paint shows them (line_figures, repeat_figures), story by story. */
static litryn_result collect_text_places(litryn_native_scene *s,
                                         const litryn_publishing_view *model)
{
    litryn_vector_clear(&s->text_places);
    if (!model->text_uses)
    {
        return LITRYN_OK;
    }
    const child *children = s->children.data;
    for (size_t i = 0; i < s->children.length; ++i)
    {
        const child *c = &children[i];
        const litryn_native_figure *list = c->owner->figures.data;
        for (size_t f = 0; f < c->owner->figures.length; ++f)
        {
            TRY(charge(s, 1));
            REQUIRE(list[f].line < c->display.line_count);
            const size_t host = c->display.line_frames[list[f].line];
            REQUIRE(host < model->frame_count);
            litryn_publishing_text_place place;
            bool found = false;
            TRY(text_place_of(model, &list[f], &c->display.lines[list[f].line], host,
                              model->frames[host].page, &place, &found));
            if (found)
            {
                TRY(litryn_vector_append(&s->text_places, &place, 1));
            }
        }
        const litryn_native_table_repeat *repeats = c->owner->table_repeats.data;
        for (size_t k = 0; k < c->owner->table_repeats.length; ++k)
        {
            const litryn_native_table_repeat *r = &repeats[k];
            REQUIRE(r->line < c->display.line_count && r->anchor < c->display.line_count);
            size_t lo = 0, hi = c->owner->figures.length; /* In line order (repeat_figures). */
            while (lo < hi)
            {
                const size_t mid = lo + (hi - lo) / 2;
                if (list[mid].line < r->line)
                {
                    lo = mid + 1;
                }
                else
                {
                    hi = mid;
                }
            }
            for (size_t f = lo; f < c->owner->figures.length && list[f].line == r->line; ++f)
            {
                TRY(charge(s, 1));
                /* Moved as its line is onto the repeat's page (repeat_figures). */
                litryn_glyph_geometry_line line = c->display.lines[r->line];
                line.page = r->page;
                line.block_start += r->block_offset;
                line.baseline += r->block_offset;
                line.block_end += r->block_offset;
                line.inline_origin += r->inline_offset;
                litryn_native_figure moved = list[f];
                moved.inline_start += r->inline_offset;
                moved.place[0] += r->inline_offset;
                moved.place[1] += r->block_offset;
                moved.anchor[0] += r->inline_offset;
                moved.anchor[1] += r->block_offset;
                const size_t host = c->display.line_frames[r->anchor];
                REQUIRE(host < model->frame_count);
                litryn_publishing_text_place place;
                bool found = false;
                TRY(text_place_of(model, &moved, &line, host, r->page, &place, &found));
                if (found)
                {
                    TRY(litryn_vector_append(&s->text_places, &place, 1));
                }
            }
        }
    }
    return LITRYN_OK;
}

/* Where each object written in text with a wrap stands (litryn_publishing_anchor_wrap): its box
 * where it paints (figure_origin, its nudge with it) in the own coordinates of the frame its line
 * stands in, each story's figures in line order, story by story. A turned cell's is none (a table
 * beside a wrap is refused). */
static litryn_result collect_anchor_wraps(litryn_native_scene *s,
                                          const litryn_publishing_view *model)
{
    litryn_vector_clear(&s->anchor_wraps);
    const child *children = s->children.data;
    for (size_t i = 0; i < s->children.length; ++i)
    {
        const child *c = &children[i];
        const litryn_native_figure *list = c->owner->figures.data;
        for (size_t f = 0; f < c->owner->figures.length; ++f)
        {
            if (list[f].wrap.kind == LITRYN_PUBLISHING_WRAP_NONE || list[f].axes[0] ||
                list[f].axes[1] || list[f].axes[2] || list[f].axes[3])
            {
                continue;
            }
            TRY(charge(s, 1));
            REQUIRE(list[f].line < c->display.line_count && c->display.line_frames);
            const size_t frame = c->display.line_frames[list[f].line];
            REQUIRE(frame < model->frame_count);
            litryn_layout_unit x, y, width, height;
            litryn_affine turn;
            TRY(figure_origin(&list[f], &c->display.lines[list[f].line], &x, &y, &turn));
            TRY(litryn_layout_from_length(list[f].width, &width));
            TRY(litryn_layout_from_length(list[f].height, &height));
            if (x > INT64_MAX - width || y > INT64_MAX - height)
            {
                return LITRYN_ERROR_LIMIT;
            }
            /* Its frame by its story's chain, which a graph at other counts keeps. */
            const size_t story = model->frames[frame].story;
            REQUIRE(story < model->story_count);
            size_t link = 0;
            for (size_t at = model->stories[story].first_frame; at != frame; ++link)
            {
                REQUIRE(at < model->frame_count);
                TRY(charge(s, 1));
                at = model->frames[at].next;
            }
            const litryn_publishing_anchor_wrap place = {.story = story,
                                                         .link = link,
                                                         .frame = frame,
                                                         .box = {x, y, x + width, y + height},
                                                         .wrap = list[f].wrap};
            TRY(litryn_vector_append(&s->anchor_wraps, &place, 1));
        }
    }
    return LITRYN_OK;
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
    litryn_layout_unit x, y;
    litryn_affine turn;
    TRY(figure_origin(figure, line, &x, &y, &turn));
    if (figure->artwork)
    {
        size_t owner = SIZE_MAX;
        for (size_t i = 0; i < model->owner_count && owner == SIZE_MAX; ++i)
        {
            if (litryn_publishing_artwork_is(&model->owners[i], figure->resource))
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
        if (!memcmp(named, figure->digest, sizeof(named)))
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
    /* A figure's picture is no graph image: a refusal of its drawing's text stands at the first
     * image placing the same file, if any. */
    litryn_authored_origin placed = {0};
    for (size_t i = 0; i < model->image_count && !placed.length; ++i)
    {
        placed = memcmp(model->images[i].digest, resource.digest, 32)
                     ? placed
                     : model->images[i].declaration;
    }
    TRY(resource.format == LITRYN_RASTER_SVG
            ? paint_drawing(t, resource.drawing, paint.image.clip, paint.image.image, paint.source,
                            placed)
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
        t->in_text = list[f].in_text;
        t->in_text_logical = list[f].logical;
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
        t->figure = t->in_text = t->non_printing = false;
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
/* A mask's ordinal is its position in its page's stream, which a sort may have changed: each
 * MASK_OPEN's `source` holds its ordinal before the sort, less one, and each masked OPEN names that
 * ordinal; both are renumbered, page by page, as many masks as the page holds. */
static litryn_result mask_ordinals(litryn_native_scene *s)
{
    litryn_text_svg_graphic *all = s->graphics.data;
    litryn_vector ordinals;
    TRY(litryn_vector_init(&ordinals, s->allocator, sizeof(unsigned), _Alignof(unsigned)));
    litryn_result r = LITRYN_OK;
    for (size_t first = 0, end = 0; r == LITRYN_OK && first < s->graphics.length; first = end)
    {
        size_t need = 0;
        for (end = first; end < s->graphics.length && all[end].page == all[first].page; ++end)
        {
            const size_t source = all[end].source;
            need = all[end].op == LITRYN_TEXT_SVG_MASK_OPEN && source >= need ? source + 1 : need;
        }
        if (!need)
        {
            continue;
        }
        litryn_vector_clear(&ordinals);
        r = litryn_vector_reserve(&ordinals, need);
        if (r != LITRYN_OK)
        {
            break;
        }
        unsigned *ordinal = ordinals.data;
        memset(ordinal, 0, need * sizeof(*ordinal));
        unsigned next = 0;
        for (size_t i = first; r == LITRYN_OK && i < end; ++i)
        {
            if (all[i].op == LITRYN_TEXT_SVG_MASK_OPEN)
            {
                r = next < UINT_MAX && !ordinal[all[i].source] ? LITRYN_OK
                                                               : LITRYN_ERROR_INVALID_ARGUMENT;
                ordinal[all[i].source] = ++next;
            }
            else if (all[i].op == LITRYN_TEXT_SVG_OPEN && all[i].scope.mask)
            {
                r = all[i].scope.mask <= need && ordinal[all[i].scope.mask - 1]
                        ? LITRYN_OK
                        : LITRYN_ERROR_INVALID_ARGUMENT;
                all[i].scope.mask = r == LITRYN_OK ? ordinal[all[i].scope.mask - 1] : 0;
            }
        }
    }
    litryn_vector_destroy(&ordinals);
    return r;
}

#if LITRYN_NATIVE_RASTER
/* A table's header and footer rows painted again after a break (LANGUAGE §8,
 * litryn_native_table_repeat) paint their figures and objects again with their lines: each moved
 * as its line is, on the repeat's page, its records before the repeat's anchor line. Generated, as
 * the line is, it takes no figure number and no caret. `scene` holds each story's local lines'
 * scene lines from `first[story]`. */
static litryn_result repeat_figures(paint_stream *t, size_t story, const size_t *first,
                                    const size_t *scene, size_t sorted)
{
    litryn_native_scene *s = t->s;
    const child *owner = &((const child *)s->children.data)[story];
    const litryn_native_scene_line *lines = s->lines.data;
    const litryn_native_figure *list = owner->owner->figures.data;
    const size_t figures = owner->owner->figures.length;
    const litryn_native_table_repeat *repeats = owner->owner->table_repeats.data;
    for (size_t k = 0; k < owner->owner->table_repeats.length; ++k)
    {
        const litryn_native_table_repeat *r = &repeats[k];
        REQUIRE(r->line < owner->display.line_count && r->anchor < owner->display.line_count);
        size_t lo = 0, hi = figures; /* In line order: the first on the repeated line. */
        while (lo < hi)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (list[mid].line < r->line)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        for (size_t f = lo; f < figures && list[f].line == r->line; ++f)
        {
            TRY(charge(s, 1));
            const size_t anchor = scene[first[story] + r->anchor];
            litryn_glyph_geometry_line line = owner->display.lines[r->line];
            line.page = r->page;
            line.block_start += r->block_offset;
            line.baseline += r->block_offset;
            line.block_end += r->block_offset;
            line.inline_origin += r->inline_offset;
            litryn_native_figure moved = list[f];
            moved.inline_start += r->inline_offset;
            /* A turned cell's: its box, its turn's place and its anchor all move alike. */
            moved.place[0] += r->inline_offset;
            moved.place[1] += r->block_offset;
            moved.anchor[0] += r->inline_offset;
            moved.anchor[1] += r->block_offset;
            t->page = r->page;
            t->before = anchor;
            t->masks = 0;
            for (size_t g = 0; g < s->graphics.length; ++g)
            {
                const litryn_text_svg_graphic *graphic =
                    (const litryn_text_svg_graphic *)s->graphics.data + g;
                t->masks += graphic->page == t->page && graphic->op == LITRYN_TEXT_SVG_MASK_OPEN;
            }
            t->figure_map = litryn_affine_identity();
            t->figure_masked = false;
            if (sorted && moved.artwork)
            {
                TRY(figure_scopes(t, t->page, anchor, sorted));
            }
            t->figure = true;
            t->non_printing = lines[anchor].non_printing;
            const litryn_result painted = figure_paint(t, &moved, &line, story, SIZE_MAX);
            t->figure = t->non_printing = false;
            TRY(painted);
        }
    }
    return LITRYN_OK;
}

/* Each story's repeated rows' figures (repeat_figures), when any story repeats a row holding one:
 * a map from story-local lines to scene lines, held for the walk alone. */
static litryn_result collect_repeats(paint_stream *t, size_t sorted)
{
    litryn_native_scene *s = t->s;
    const child *children = s->children.data;
    bool any = false;
    size_t total = 0;
    for (size_t i = 0; i < s->children.length; ++i)
    {
        const litryn_native_presentation *p = children[i].owner;
        any |= p->table_repeats.length && p->figures.length;
        total += children[i].display.line_count;
    }
    if (!any)
    {
        return LITRYN_OK;
    }
    REQUIRE(total == s->lines.length);
    size_t *first = NULL, *scene = NULL;
    litryn_result r = litryn_allocate(s->allocator, s->children.length * sizeof(size_t),
                                      _Alignof(size_t), (void **)&first);
    if (r == LITRYN_OK && total)
    {
        r = litryn_allocate(s->allocator, total * sizeof(size_t), _Alignof(size_t),
                            (void **)&scene);
    }
    if (r == LITRYN_OK)
    {
        const litryn_native_scene_line *lines = s->lines.data;
        for (size_t i = 0, sum = 0; i < s->children.length; ++i)
        {
            first[i] = sum;
            sum += children[i].display.line_count;
        }
        for (size_t i = 0; i < total; ++i)
        {
            scene[first[lines[i].owner.story] + lines[i].owner.local] = i;
        }
        for (size_t i = 0; r == LITRYN_OK && i < s->children.length; ++i)
        {
            const litryn_native_presentation *p = children[i].owner;
            r = p->table_repeats.length && p->figures.length
                    ? repeat_figures(t, i, first, scene, sorted)
                    : LITRYN_OK;
        }
    }
    if (scene)
    {
        litryn_deallocate(s->allocator, scene, total * sizeof(size_t), _Alignof(size_t));
    }
    if (first)
    {
        litryn_deallocate(s->allocator, first, s->children.length * sizeof(size_t),
                          _Alignof(size_t));
    }
    return r;
}
#endif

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
#if LITRYN_NATIVE_RASTER
    TRY(collect_repeats(t, sorted));
#endif
    TRY(sort_records(s, 0));
    return mask_ordinals(s);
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
static litryn_result collect_graphics(litryn_native_scene *s, const litryn_publishing *publishing,
                                      const litryn_publishing_view *model,
                                      litryn_raster_image *const *resources, size_t resource_count)
{
#if !LITRYN_NATIVE_RASTER
    (void)resources;
    (void)resource_count;
    REQUIRE(!model->image_count);
#else
    TRY(litryn_vector_reserve(&s->images, model->image_count));
#endif
    TRY(collect_text_places(s, model));
    TRY(collect_anchor_wraps(s, model));
    /* Reserved at once and never grown, so every record may point into it. */
    TRY(litryn_vector_append(&s->paths, model->path_segments, model->path_segment_count));
    /* A record for each drawn object, as a page of shapes and pictures needs: no doubling for
     * those, and an artwork used more than once, or groups, grow it as usual. */
    TRY(litryn_vector_reserve_exact(&s->graphics, s->graphics.length + model->graphic_count +
                                                      model->image_count));
    const litryn_native_scene_line *lines = s->lines.data;
    const child *children = s->children.data;
    paint_stream t = {.s = s,
                      .model = model,
                      .publishing = publishing,
                      .resources = resources,
                      .resource_count = resource_count,
                      .paths = s->paths.data,
                      .stops = model->stops,
                      .next_source = model->graphic_count + model->image_count};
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
                    if (group_has_scope(model, node))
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
                    if (group_has_scope(model, node))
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
                     * (LANGUAGE §5): fill and stroke behind its text. */
                    const litryn_publishing_node *node = &model->nodes[layer->node];
                    const litryn_publishing_frame *frame = &model->frames[layer->object];
                    const bool scoped = group_has_scope(model, node);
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
                    const bool scoped = layer->node != SIZE_MAX &&
                                        group_has_scope(model, &model->nodes[layer->node]);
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
                     * artwork's graphics, inside the use's own scope; written in text, inside
                     * the use's place in its line (litryn_publishing_instance.in_text). */
                    size_t chain[LITRYN_PUBLISHING_GROUP_DEPTH];
                    size_t count = 0;
                    const litryn_publishing_instance *item = &model->instances[layer->object];
                    const size_t text = item->resolved.node;
                    for (size_t at = text < model->node_count ? model->nodes[text].parent
                                                              : SIZE_MAX;
                         at != SIZE_MAX; at = model->nodes[at].parent)
                    {
                        if (group_has_scope(model, &model->nodes[at]))
                        {
                            REQUIRE(count < LITRYN_PUBLISHING_GROUP_DEPTH);
                            chain[count++] = at;
                        }
                    }
                    if (count || item->in_text || t.boxes)
                    {
                        ADVANCE();
                    }
                    if (item->in_text)
                    {
                        const litryn_text_svg_scope placed = {.matrix = item->matrix,
                                                              .opacity = LITRYN_AFFINE_ONE};
                        TRY(stream_op(&t, LITRYN_TEXT_SVG_OPEN, &placed));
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
                    if (count || item->in_text)
                    {
                        ADVANCE();
                        for (size_t k = 0; k < count; ++k)
                        {
                            TRY(close_group(&t, &model->nodes[chain[k]]));
                        }
                        if (item->in_text)
                        {
                            TRY(stream_op(&t, LITRYN_TEXT_SVG_CLOSE, NULL));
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

/* The editing index's page chunks, when its orders are implicit (PUBLISHING
 * "Proportionate updates"): a page whose lines are one story's consecutive lines takes that story's
 * own chunk for the page, placed with the story's bases (assemble_pages checks its boxes again);
 * any other page's cells are read and renumbered into a new chunk. The inspection's regions are
 * placed or read the same way (its assembly validates every region again). */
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

/* Each page, frame, story and paginate a link of the text names (LANGUAGE §12), once: where
 * output leads it. A label a heading, figure, table or equation holds is one of theirs instead
 * (ids are one namespace), and an id nothing has stays a missing target. */
static litryn_result link_places(litryn_native_scene *s, const litryn_publishing *publishing,
                                 const litryn_publishing_view *model,
                                 const litryn_native_presentation *const *owners, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_native_link *links = owners[i] ? owners[i]->links.data : NULL;
        for (size_t k = 0; links && k < owners[i]->links.length; ++k)
        {
            const scene_place *seen = s->places.data;
            bool known = !links[k].label[0];
            for (size_t j = 0; j < s->places.length && !known; ++j)
            {
                known = !strcmp(seen[j].label, links[k].label);
            }
            size_t row = 0;
            const litryn_publishing_element kind =
                known ? LITRYN_PUBLISHING_ELEMENT_NONE
                      : litryn_publishing_element_find(publishing, links[k].label, &row);
            scene_place place = {.kind = kind, .row = row};
            if (kind == LITRYN_PUBLISHING_ELEMENT_FRAME)
            {
                if (row >= model->frame_count)
                {
                    continue;
                }
                const litryn_publishing_frame *frame = &model->frames[row];
                place.row = frame->page;
                TRY(frame_unit(frame->lengths[LITRYN_PUBLISHING_X], &place.at[0]));
                TRY(frame_unit(frame->lengths[LITRYN_PUBLISHING_Y], &place.at[1]));
            }
            if (kind != LITRYN_PUBLISHING_ELEMENT_NONE)
            {
                place.label = links[k].label;
                TRY(litryn_vector_append(&s->places, &place, 1));
            }
        }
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
    /* Every record below is written into storage reserved here, none appended one by one. */
    REQUIRE(!s->lines.length && !s->cells.length && !components->length && !pages->length);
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
            ((litryn_inspection_component *)components->data)[components->length++] = entry;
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
        sorted = line_less(&lines[i - 1], &lines[i], s->children.data, &model);
    }
    for (size_t i = line_count / 2; !sorted && i; --i)
    {
        TRY(sift(s, &model, i - 1, line_count));
    }
    for (size_t i = line_count; !sorted && i > 1; --i)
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
        ((litryn_native_scene_ref *)s->cells.data)[s->cells.length++] =
            (litryn_native_scene_ref){0, k};
    }
    if (borrow)
    {
        s->inspection = children[0].owner->inspection;
        s->interaction = children[0].owner->interaction.geometry;
        s->borrowed = true;
        return collect_graphics(s, publishing, &model, resources, resource_count);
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
    return collect_graphics(s, publishing, &model, resources, resource_count);
}

void litryn_native_scene_text_places(const litryn_native_scene *s,
                                     const litryn_publishing_text_place **items, size_t *count)
{
    *items = s ? s->text_places.data : NULL;
    *count = s ? s->text_places.length : 0;
}

void litryn_native_scene_anchor_wraps(const litryn_native_scene *s,
                                      const litryn_publishing_anchor_wrap **items, size_t *count)
{
    *items = s ? s->anchor_wraps.data : NULL;
    *count = s ? s->anchor_wraps.length : 0;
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
    if (s->faces)
    {
        litryn_text_svg_outlines_close(s->faces);
    }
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
    litryn_vector *held = s->held.data;
    for (size_t i = 0; i < s->held.length; ++i)
    {
        litryn_vector_destroy(&held[i]);
    }
    litryn_vector_destroy(&s->held);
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
    INIT(&s->held, litryn_vector);
    INIT(&s->bleed, litryn_text_svg_page_extent);
    INIT(&s->spreads, litryn_text_svg_spread_page);
    INIT(&s->document_identity, unsigned char);
    INIT(&s->page_labels, litryn_text_svg_page_label);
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
    if (count > *storage / (sizeof(*out->graphics) + sizeof(*out->held)))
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
    if (pdf && s->places.length > SIZE_MAX - label_count)
    {
        return LITRYN_ERROR_LIMIT;
    }
    label_count += pdf ? s->places.length : 0;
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
    /* Each child's display, first global line and first tag: sized to the children (DEVELOPMENT "No
     * artificial limits"). */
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
                    (litryn_text_svg_destination){.name = labels[k].label, .line = at_line};
            }
        }
    }
    /* Then each page, frame, story and paginate a link names: a story's first line, if it has a
     * printing one; a frame's page and point; a page whole. */
    const scene_place *places = s->places.data;
    for (size_t k = 0; logical && k < s->places.length; ++k)
    {
        litryn_text_svg_destination d = {.name = places[k].label,
                                         .line = SIZE_MAX,
                                         .page = places[k].row,
                                         .left = places[k].at[0],
                                         .top = places[k].at[1],
                                         .fit = places[k].kind == LITRYN_PUBLISHING_ELEMENT_PAGE};
        if (places[k].kind == LITRYN_PUBLISHING_ELEMENT_STORY)
        {
            const size_t story = places[k].row;
            if (story >= s->children.length || !children[story].display.line_count)
            {
                continue;
            }
            d.line = logical[count + first[story]];
            if (lines[d.line].non_printing)
            {
                continue;
            }
        }
        else if (places[k].row >= s->page_labels.length)
        {
            continue;
        }
        bool known = false;
        for (size_t i = 0; i < destination_count && !known; ++i)
        {
            known = !strcmp(destinations[i].name, d.name);
        }
        if (!known)
        {
            destinations[destination_count++] = d;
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
    /* Each Formula's MathML (LANGUAGE §12), from its TeX: parsed again here, where only a PDF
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

/* An ink exactly (LANGUAGE §5): its space, flags, spot ink and four channels. */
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
        /* Desired spacing (LANGUAGE §6) only where some is set, so facts without it stay. */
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
        /* A turned glyph, only where turned: its inline axis, and its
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
        /* A leaning glyph (LANGUAGE §6), only where it leans. */
        if (style->lean[0] || style->lean[1])
        {
            FACTS((litryn_u64)style->lean[0], (litryn_u64)style->lean[1]);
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

/* facts_emit's scopes, masks and paint, in stream order, `renumbered` room for `most` masks. */
static litryn_result facts_graphics(const litryn_native_scene *s,
                                    const litryn_publishing_view *model, facts_writer *w,
                                    unsigned *renumbered, size_t most)
{
    const litryn_text_svg_graphic *graphics = s->graphics.data;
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
            REQUIRE(seen < most);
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
        /* A drawn shape or an image has no id (LANGUAGE §3): its rank is its identity. */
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
            /* What its paint prints as, and whether it overprints (LANGUAGE §5). */
            TRY(facts_ink(w, &g->ink));
            FACTS(g->overprint);
        }
        for (size_t k = 0; k < g->gradient.count; ++k)
        {
            if (g->gradient.stops[k].ink.space)
            {
                FACTS(k);
                TRY(facts_ink(w, &g->gradient.stops[k].ink));
            }
        }
        if (g->even_odd || g->miter || g->gradient.placed)
        {
            /* A placed SVG's: an even-odd fill, a miter limit, a gradient's own geometry. */
            TRY(facts_name(w, "<svg>"));
            FACTS(g->even_odd, (litryn_u64)g->miter, g->gradient.placed,
                  (litryn_u64)g->gradient.geometry[0], (litryn_u64)g->gradient.geometry[1],
                  (litryn_u64)g->gradient.geometry[2], (litryn_u64)g->gradient.geometry[3]);
            if (g->gradient.radial &&
                (g->gradient.geometry[4] || g->gradient.geometry[5] != g->gradient.geometry[2]))
            {
                /* An elliptic radial one's second radius (a circle's is its first, turned). */
                FACTS((litryn_u64)g->gradient.geometry[4], (litryn_u64)g->gradient.geometry[5]);
            }
        }
        if (g->cap || g->join || g->align || g->dash_count)
        {
            /* A stroke's line other than butt, mitred, centred and solid (LANGUAGE §5). */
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
    return LITRYN_OK;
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
    /* Output's paint: a record on a non-printing layer is not part of it (LANGUAGE §12). */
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
    /* Print colour (LANGUAGE §5): the spot inks and the CMYK profile's bytes, when any. */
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
        FACTS(story->instance, story->first_frame == SIZE_MAX ? UINT64_MAX : story->first_frame);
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
    /* A mask's ordinal counts its page's output definitions: a table of a page's masks. */
    size_t most = 0;
    for (size_t i = 0, held = 0; i < s->graphics.length; ++i)
    {
        held = i && graphics[i].page == graphics[i - 1].page ? held : 0;
        held += graphics[i].op == LITRYN_TEXT_SVG_MASK_OPEN;
        most = held > most ? held : most;
    }
    litryn_vector table;
    TRY(litryn_vector_init(&table, w->bytes.allocator, sizeof(unsigned), _Alignof(unsigned)));
    litryn_result tabled = litryn_vector_reserve(&table, most);
    tabled = tabled == LITRYN_OK ? facts_graphics(s, model, w, table.data, most) : tabled;
    litryn_vector_destroy(&table);
    TRY(tabled);
    /* A table's rows painted again after its breaks (LANGUAGE §8): which lines, where. */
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
        /* A paginate's text that fits no column is a problem standing in (problem 3091), left
         * out from there: it is listed, not blocked here. */
        bool unplaced = false;
        const litryn_vector *stood = &children[i].owner->stand_ins;
        for (size_t k = 0; k < stood->length && !unplaced; ++k)
        {
            unplaced = ((const litryn_publishing_problem *)stood->data)[k].hint ==
                       LITRYN_PUBLISHING_HINT_UNPLACED;
        }
        if (children[i].owner->layout.overset && !unplaced)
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
                e.minimum = p->composed.reason == 4   ? 0
                            : p->composed.reason == 3 ? cause->keep.minimum_after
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
                flow == SIZE_MAX || flow != flow_failed    ? LITRYN_NATIVE_OVERSET_RAN_OUT
                : flow_outcome == LITRYN_NATIVE_FLOW_LIMIT ? LITRYN_NATIVE_OVERSET_FLOW_LIMIT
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

static void output_problem(litryn_native_output_problem *problems, size_t cap, size_t *count,
                           litryn_publishing_hint hint, litryn_authored_origin origin)
{
    if (*count < cap)
    {
        problems[*count] = (litryn_native_output_problem){hint, origin};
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
                                litryn_allocator a, litryn_native_output_problem *problems,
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
        output_problem(problems, cap, count, LITRYN_PUBLISHING_HINT_PDFX_PAGE_SIZE, at);
    }
    if (reported)
    {
        litryn_deallocate(a, reported, flows, 1);
    }
    return LITRYN_OK;
}

litryn_result litryn_native_scene_pdfx(const litryn_native_scene *s,
                                       const litryn_publishing *publishing, litryn_allocator a,
                                       litryn_native_output_problem *problems, size_t cap,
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
        output_problem(problems, cap, count, LITRYN_PUBLISHING_HINT_PDFX_PROFILE, document);
    }
    else if (!litryn_text_svg_pdfx_profile(s->cmyk_profile.data, s->cmyk_profile.length))
    {
        output_problem(problems, cap, count, LITRYN_PUBLISHING_HINT_PDFX_OUTPUT_PROFILE,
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
        output_problem(problems, cap, count, LITRYN_PUBLISHING_HINT_PDFX_TITLE, document);
    }
    /* A string may write a control character as \u{...}, which XML cannot carry: at each field's
     * value so written. */
    for (size_t i = 0; i < 4; ++i)
    {
        if (!litryn_text_svg_pdfx_text((const unsigned char *)s->document_identity.data +
                                           s->identity_at[i],
                                       s->identity_length[i]))
        {
            output_problem(problems, cap, count, LITRYN_PUBLISHING_HINT_PDFX_IDENTITY,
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
                output_problem(problems, cap, count, LITRYN_PUBLISHING_HINT_PDFX_IMAGE_PROFILE,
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
                output_problem(problems, cap, count, hints[bit], at);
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

/* Whether the person holds a licence to embed this face's file: its digest is one licensed. */
static bool embedding_licensed(const litryn_publishing_font *font, const unsigned char *licensed,
                               size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        if (!memcmp(licensed + 32 * i, font->digest, 32))
        {
            return true;
        }
    }
    return false;
}

litryn_result litryn_native_scene_embedding(const litryn_native_scene *s,
                                            const litryn_publishing *publishing, litryn_allocator a,
                                            const unsigned char *licensed, size_t licensed_count,
                                            litryn_native_output_problem *problems, size_t cap,
                                            size_t *count)
{
    litryn_publishing_view view;
    if (!s || !publishing || !count || (cap && !problems) || (licensed_count && !licensed) ||
        !litryn_allocator_is_valid(a) || litryn_publishing_get(publishing, &view) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *count = 0;
    bool restricted = false;
    for (size_t i = 0; i < view.font_count && !restricted; ++i)
    {
        restricted = view.fonts[i].embedding == LITRYN_FONT_EMBEDDING_RESTRICTED &&
                     !embedding_licensed(&view.fonts[i], licensed, licensed_count);
    }
    if (!restricted)
    {
        return LITRYN_OK; /* Nothing to look for: no scene walk. */
    }
    litryn_vector faces = {0};
    TRY(litryn_native_scene_face_uses(s, a, &faces));
    const litryn_u64 *drawn = faces.data;
    for (size_t i = 0; i < view.font_count; ++i)
    {
        bool used = false;
        for (size_t k = 0; k < faces.length && !used; ++k)
        {
            used = litryn_font_face_id(drawn[k]) == i + 1;
        }
        if (used && view.fonts[i].embedding == LITRYN_FONT_EMBEDDING_RESTRICTED &&
            !embedding_licensed(&view.fonts[i], licensed, licensed_count))
        {
            output_problem(problems, cap, count, LITRYN_PUBLISHING_HINT_FONT_EMBEDDING,
                           view.fonts[i].declaration);
        }
    }
    litryn_vector_destroy(&faces);
    return LITRYN_OK;
}

litryn_result litryn_native_scene_face_uses(const litryn_native_scene *s, litryn_allocator a,
                                            litryn_vector *out)
{
    if (!s || !out || !litryn_allocator_is_valid(a))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector faces;
    TRY(litryn_vector_init(&faces, a, sizeof(litryn_u64), _Alignof(litryn_u64)));
    litryn_result r = LITRYN_OK;
    const child *children = s->children.data;
    for (size_t c = 0; r == LITRYN_OK && c < s->children.length; ++c)
    {
        const litryn_text_display_view *d = &children[c].display;
        size_t page = 0;
        litryn_u64 last = 0; /* No face value is zero. */
        for (size_t i = 0; r == LITRYN_OK && i < d->draw_count; ++i)
        {
            const litryn_text_display_page_records *records =
                litryn_text_display_seek(d, &page, i, 1);
            const litryn_u64 face =
                litryn_text_display_page_draw(records, i - records->first_draw).geometry.face.value;
            if (face == last)
            {
                continue;
            }
            last = face;
            /* A sorted set by binary search: a document draws in few faces. */
            const litryn_u64 *held = faces.data;
            size_t low = 0, high = faces.length;
            while (low < high)
            {
                const size_t mid = low + (high - low) / 2;
                if (held[mid] < face)
                {
                    low = mid + 1;
                }
                else
                {
                    high = mid;
                }
            }
            if (low < faces.length && held[low] == face)
            {
                continue;
            }
            r = litryn_vector_append(&faces, &face, 1);
            if (r == LITRYN_OK && low + 1 < faces.length)
            {
                litryn_u64 *at = faces.data;
                memmove(at + low + 1, at + low, (faces.length - 1 - low) * sizeof(*at));
                at[low] = face;
            }
        }
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&faces);
        return r;
    }
    litryn_vector_destroy(out);
    *out = faces;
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
