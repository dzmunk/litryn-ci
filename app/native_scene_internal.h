/* The native scene's types and the calls its files make into each other. */
#ifndef LITRYN_NATIVE_SCENE_INTERNAL_H
#define LITRYN_NATIVE_SCENE_INTERNAL_H

#include "effect_raster.h"
#include "native_scene.h"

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
    /* Where the pages and frames of all it holds stand in the publication, borrowed. */
    const litryn_text_stand *stand;
    /* Its exact lines only (child_check); placed_lines counts every placed one, whose geometry
     * anchored figures read. */
    litryn_text_display_view display;
    size_t placed_lines;
    litryn_inspection_view inspection;
    litryn_native_edit_view edit;
    size_t components, targets, groups, reading;
    /* The first segments of its two indexes that are on a page still to come, while the scene is
     * put together, its pages in order. */
    size_t segment, inspection_segment;
} child;

/* Cells of the scene that are one of its texts', in the text's order: from the scene's cell `first`
 * up to the next entry's, those from the text's cell own.local on. */
typedef struct scene_cells
{
    size_t first;
    litryn_native_scene_ref own;
} scene_cells;

struct litryn_native_scene
{
    litryn_allocator caller, allocator;
    litryn_native_scene_limits limits;
    size_t live, peak, visits, records;
    bool limited;
    bool problem; /* litryn_native_scene_problem */
    litryn_inspection_identity identity;
    litryn_vector children, graphics, images;
    litryn_vector runs; /* litryn_native_scene_run, the lines' in order. */
    size_t line_count;
    /* bool, one a page: some text on it left it pending; empty where every page is exact. */
    litryn_vector pending;
    litryn_vector cells; /* scene_cells, whose the scene's cells are: one a segment of its index. */
    litryn_stage_count counted; /* litryn_native_scene_view.counted */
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
    /* The semantic order of the single stories. Copies follow in placement
     * order and need no permutation or flags in the scene. */
    size_t *reading;
    size_t single_story_count;
    /* Each page's bleed and media reach by edge in layout units (litryn_text_svg_page_extent), for
     * proofs and PDF; bleed_status keeps a conversion's refusal for them alone, as other output
     * has no bleed. */
    litryn_vector bleed;
    litryn_result bleed_status;
    /* Each page's place in its spread for the editor's fragment (litryn_text_svg_spread_page);
     * empty when no page is in a spread. */
    litryn_vector spreads;
    /* `\document(paper-color:)`, which the editor's fragment paints under each page. */
    bool paper_set;
    litryn_u32 paper_rgb;
    /* The document's identity, copied from the graph for PDF (title, author, description,
     * keywords): offsets into `identity`. */
    litryn_vector document_identity;
    size_t identity_at[4], identity_length[4];
    /* litryn_text_svg_page_label, one per page, each label held whole in `labels`. */
    litryn_vector page_labels;
    /* litryn_text_svg_tag, one per described page image. Labels and alt text outlive the graph. */
    litryn_vector page_pictures;
    litryn_held_text labels;
    litryn_vector places; /* scene_place, one per element id a link names. */
    /* Where each copy of a use of an artwork holding text written in text stands
     * (litryn_publishing_text_place), found from the stories' figures (collect_text_places). */
    litryn_vector text_places;
    /* Where each object written in text whose text wrap reaches another text's column stands
     * (litryn_publishing_anchor_wrap), found from where the stories' texts stood them
     * (collect_anchor_wraps). */
    litryn_vector anchor_wraps;
    /* The document's spot inks and its CMYK profile's bytes, copied from the graph and its bank
     * for PDF (LANGUAGE §5); an empty profile is device CMYK. */
    litryn_vector spots, cmyk_profile;
    litryn_native_inspection *inspection;
    litryn_native_edit *interaction;
};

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

/* A figure or object of a story to paint (figure_uses): before scene line `at`, its own, or, one
 * displaced (litryn_native_figure), inside the scope of the frame `at` it stands in, after that
 * frame's lines when its own line comes later (`after`), else before them. */
typedef struct figure_use
{
    size_t at;
    size_t line; /* Its own scene line; SIZE_MAX for one on no exact page. */
    size_t story, figure;
    bool after;
    bool painted;
} figure_use;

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
    size_t run; /* While the pages' trees paint: the run `before` starts, past the last one's. */
    litryn_vector lined, displaced; /* figure_use, each by `at`. */
    /* A figure's own line, and where one in a line's text (in_text) stands in its display
     * (litryn_text_svg_graphic.figure_line, in_text). */
    size_t figure_line, in_text_logical;
    size_t frame; /* The paint position plus one of the frame whose own paint is added now. */
    /* While a use written in text paints: one more than the first text row of the copy that stands
     * there (text_copy); zero for none. */
    size_t copy;
    /* While a table's rule paints (LANGUAGE §8): the table's box, left, top, right and bottom,
     * which a gradient rule spans (edge_gradient); NULL otherwise. */
    const litryn_layout_unit *edge_span;
    /* The records of the scopes and mask definitions open now, innermost last; for a mask
     * definition, the map of the scope it masks, whose coordinates its body paints in. */
    size_t open[4 * LITRYN_PUBLISHING_GROUP_DEPTH + 8];
    litryn_affine mask_maps[4 * LITRYN_PUBLISHING_GROUP_DEPTH + 8];
    /* While collect_figures paints a figure set in text: the product of the scopes open where its
     * records will stand in the sorted stream (figure_scopes), which this stream has closed, and
     * whether a mask's body is among them; the identity and none where they are open. */
    litryn_affine figure_map;
    /* The innermost shaded group open now, if any: its effects' image records, waiting for its
     * content, and its inner scope's record (its own mask's definition's, when it has one). */
    size_t shade_images[LITRYN_PUBLISHING_SHADES + 1], shade_inner; /* The last a feather's. */
    const litryn_publishing_effect *shade_effect; /* Its effects, while `shading`. */
    /* A shaded group drawn in page space (litryn_publishing_effect.shade_device): the map from
     * its parent's coordinates to the page, the product of the scopes open around it. */
    litryn_affine shade_map;
    /* The shaded groups open around the innermost, outermost first: each one's state above, kept
     * while a group inside it paints its own effects (which its records then hold), restored when
     * that group closes. Their records all stand before the inner group's, so nothing the inner
     * one moves shifts them. */
    shade_level outer[2 * LITRYN_PUBLISHING_GROUP_DEPTH + 4];
    unsigned outer_count;
    unsigned masks; /* Mask definitions on this page, so far. */
    unsigned open_count;
    /* The refusal paint makes at the group open now, if any (open_group's, which only
     * close_group's reports). */
    litryn_publishing_hint shade_refused;
    bool figure; /* What is added now paints a story's figure. */
    bool in_text;
    bool non_printing; /* What is added now is on a non-printing layer: shown, never output. */
    bool boxes;        /* Some story has a paragraph box (LANGUAGE §6) or a table (§8). */
    bool figure_masked;
    bool shading;
    bool shade_device;
} paint_stream;

#if LITRYN_NATIVE_RASTER

/* A placed SVG as native paint: a scope clipping to its window, then one mapping the drawing's
 * user units through its viewport onto the image's rectangle, then its items, every record the
 * image's `source`. `clip` and `image` are the
 * image's window and rectangle on the page. */
enum
{
    WINDOW_BLOCK = 64
};
#endif

/* An effect's pixels, shared by the scenes that paint them and the cache that keeps them, released
 * by the last on the allocator that made them. */
typedef struct effect_block
{
    size_t references;
    litryn_allocator allocator;
    litryn_effect_pixels pixels;
    unsigned char digest[32]; /* The PNG's SHA-256, computed once. */
} effect_block;

struct litryn_effect_cache
{
    litryn_allocator allocator;
    litryn_vector entries; /* effect_entry */
    size_t limit, bytes, generation, hits, misses;
};

litryn_result litryn_native_scene_child_check(
    const litryn_source *source, const litryn_authored_result *authored,
    const litryn_publishing *publishing, const litryn_publishing_view *model, size_t story,
    litryn_u64 publication, const litryn_native_presentation *p, const litryn_text_stand *stand,
    bool retained, bool asked, child *out);

/* The scene line showing line `local` of story `story`; SIZE_MAX for one no exact page shows. */
size_t litryn_native_scene_shown_line(const litryn_native_scene *s, size_t story, size_t local);

/* Whether a story stopped short of its last page (PUBLISHING "Pending pages"): a pending page has
 * no records, and output is of whole stories. */
bool litryn_native_scene_stopped(const litryn_native_scene *s);

/* Whether some text on page `page` left it pending. */
static inline bool litryn_native_scene_page_pending(const litryn_native_scene *s, size_t page)
{
    return page < s->pending.length && ((const bool *)s->pending.data)[page];
}

litryn_result litryn_native_scene_stream_add(paint_stream *t, const litryn_text_svg_graphic *paint);

#if LITRYN_NATIVE_RASTER

litryn_result litryn_native_scene_bank_image(paint_stream *t, const unsigned char *digest,
                                             litryn_raster_image **selected,
                                             litryn_raster_view *resource);

litryn_result litryn_native_scene_paint_drawing(paint_stream *t, const litryn_svg_drawing *d,
                                                const litryn_layout_unit clip[4],
                                                const litryn_layout_unit image[4], size_t source,
                                                litryn_authored_origin at);
#endif

litryn_result litryn_native_scene_hold_dash(litryn_native_scene *s, const litryn_layout_unit *dash,
                                            size_t count, litryn_text_svg_graphic *paint);

litryn_result litryn_native_scene_record_gradient(paint_stream *t, const litryn_gradient *g,
                                                  litryn_text_svg_gradient *gr);

litryn_result litryn_native_scene_frame_unit(litryn_quantity_length v, litryn_layout_unit *out);

litryn_result litryn_native_scene_effect_refused(paint_stream *t, litryn_authored_origin at,
                                                 litryn_publishing_hint hint);

void litryn_native_scene_block_release(effect_block *b);

void litryn_native_scene_cache_begin(litryn_effect_cache *c);

void litryn_native_scene_cache_sweep(litryn_effect_cache *c);

litryn_result litryn_native_scene_shade_paint(paint_stream *t, const litryn_publishing_node *node);

litryn_result litryn_native_scene_spread_places(litryn_native_scene *s,
                                                const litryn_publishing_view *model);

litryn_result litryn_native_scene_collect_graphics(litryn_native_scene *s,
                                                   const litryn_publishing *publishing,
                                                   const litryn_publishing_view *model,
                                                   litryn_raster_image *const *resources,
                                                   size_t resource_count);

/* Whether its queries are asked, here or elsewhere: its texts have edit targets and an editing
 * index then, and so does it. */
static inline bool scene_asked(const litryn_native_scene *s)
{
    return s->limits.queries != LITRYN_PUBLICATION_QUERIES_NONE;
}

static inline litryn_result charge(litryn_native_scene *s, size_t count)
{
    if (count > s->limits.visits - s->visits)
    {
        return LITRYN_ERROR_LIMIT;
    }
    s->visits += count;
    return LITRYN_OK;
}

static inline litryn_result records(litryn_native_scene *s, size_t count, size_t *total)
{
    if (count > s->limits.records - s->records || count > SIZE_MAX - *total)
    {
        return LITRYN_ERROR_LIMIT;
    }
    s->records += count;
    *total += count;
    return LITRYN_OK;
}

static inline bool identity(litryn_inspection_identity a, litryn_inspection_identity b)
{
    return a.frame == b.frame && a.evaluation == b.evaluation && a.resources == b.resources &&
           a.source == b.source && a.revision == b.revision && a.source_length == b.source_length;
}

static inline litryn_result stream_op(paint_stream *t, litryn_text_svg_op op,
                                      const litryn_text_svg_scope *scope)
{
    litryn_text_svg_graphic paint = {
        .op = op, .source = 0, .page = t->page, .before_line = t->before};
    if (scope)
    {
        paint.scope = *scope;
    }
    return litryn_native_scene_stream_add(t, &paint);
}

#endif
