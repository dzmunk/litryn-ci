#ifndef LITRYN_TEXT_SVG_H
#define LITRYN_TEXT_SVG_H
#include "affine.h"
#include "image_colour.h"
#include "litryn/vector.h"
#include "path_geometry.h"
#include "text_display.h"

/* The widest segment allowance: segments are counted in a size_t and charged as int64. */
#define LITRYN_TEXT_SVG_SEGMENTS_UNBOUNDED \
    ((size_t)(SIZE_MAX < (litryn_u64)INT64_MAX ? SIZE_MAX : (size_t)INT64_MAX))

/* How far a line painted again elsewhere is moved (litryn_text_svg_line.repeated). */
typedef struct litryn_text_svg_repeat
{
    litryn_layout_unit inline_offset, block_offset;
} litryn_text_svg_repeat;

/* Where a page of a spread stands when the editor's preview shows its pages side by side
 * (LANGUAGE §7), in layout units: `kind` 1 for the spread's first page, 2 a later one, 3 its
 * last, 0 a page alone; `left` from the left of the box around its pages, `half` half that box's
 * width, `rise` its top below the bottom of the page before it (the first page: below the box's
 * top), and `tail` the box's bottom below its own (the last page). */
typedef struct litryn_text_svg_spread_page
{
    unsigned char kind;
    litryn_layout_unit left, half, rise, tail;
} litryn_text_svg_spread_page;

typedef struct litryn_text_svg_limits
{
    size_t outlines, segments, output_bytes, font_bytes, faces, storage_bytes;
    int64_t provider_work;
    litryn_u64 publication; /* Written on a publication's pages; its parts may be from earlier. */
    /* The editor's form: each run of consecutive glyphs is one `<g data-glyphs>` element holding
     * the glyphs' exact draw records instead of one `<use>` each (OUTPUT, Glyph runs).
     * Proofs, PDF and standalone HTML keep `<use>`. */
    bool glyph_runs;
    /* A publication's repeated lines' places, one for each repeated line in the order its lines
     * hold them; none (NULL, zero) without one. */
    const litryn_text_svg_repeat *repeats;
    size_t repeat_count;
    /* The editor's preview paints each page's paper in the document's paper colour
     * (`\document(paper-color:)`, LANGUAGE §5), 0xRRGGBB; white without one. Output never does. */
    bool paper_set;
    litryn_u32 paper_rgb;
    /* PDF: every stream the writer generates is written as it is (no /Filter), and image
     * samples in stored deflate blocks, for reading by eye and by tests; otherwise (false, the
     * default) each is compressed (deflate.h; OUTPUT, "PDF output size"). */
    bool uncompressed;
} litryn_text_svg_limits;

/* Bounds nothing: a publication's paint takes the memory it needs. */
static inline litryn_text_svg_limits litryn_text_svg_unlimited(void)
{
    return (litryn_text_svg_limits){.outlines = SIZE_MAX,
                                    .segments = LITRYN_TEXT_SVG_SEGMENTS_UNBOUNDED,
                                    .output_bytes = SIZE_MAX,
                                    .font_bytes = SIZE_MAX,
                                    .faces = SIZE_MAX,
                                    .storage_bytes = SIZE_MAX,
                                    .provider_work = INT64_MAX};
}

typedef struct litryn_text_svg_work
{
    size_t outlines, empty_outlines, segments, glyphs, bytes, peak_bytes, graphics, rules;
    size_t crossings; /* Outlines read for where a line under or over the text meets them. */
    size_t pdf_page_order_draws; /* Draws visited for the boxes that constrain page order. */
    size_t pdf_font_clusters;    /* Cluster records read to assign PDF glyphs and widths. */
    size_t appends; /* Writes to the output buffer, including staged streams and empty writes. */
    int64_t provider_work;
} litryn_text_svg_work;

typedef struct litryn_text_svg_decimal
{
    char bytes[20]; /* NUL-terminated; length excludes the terminator. */
    size_t length;
} litryn_text_svg_decimal;

/* Backend-only fixed decimal approximation, a million with its sign past one. Binary64
 * round-to-nearest arithmetic gives absolute error <= 0.625e-9 relative to
 * the input, not necessarily its nearest decimal. Rounded zero has no sign.
 * Nonfinite refusal and invalid arguments leave the output unchanged. */
litryn_result litryn_text_svg_format_number(double, litryn_text_svg_decimal *);
/* The same value as PDF writes it, in the fewest characters: its trailing zeros dropped, a point
 * left bare dropped, and a whole part of zero (".5", "-.5"). Refuses as that does. */
litryn_result litryn_text_svg_pdf_number(double, litryn_text_svg_decimal *);

/* Backend-only approximation of a validated draw: a,b,c,d,e,f. Positions are
 * not rescaled; only outline x receives expansion. Failure preserves six values. */
litryn_result litryn_text_svg_transform(const litryn_text_draw *, const litryn_text_draw_style *,
                                        double out[6]);

/* Bounded SVG page fragments, opaque nonzero-winding outlines, for trusted host serializers to
 * embed; they contain no source markup. No source access or
 * shaping; draws are reused by exact bundle-entry/glyph key. Output unchanged
 * on all failures. Provider allocations are outside the caller allocator.
 * Each use retains exact diagnostic data in a space-delimited data-draw tuple:
 * version(3), line, face, glyph, x, y, materialized-size, size-n, size-d, upem,
 * expansion-n, expansion-d, cluster, logical-start, logical-length. Line, cluster
 * and logical-start are relative to the smallest such value among the page's
 * draws, so unchanged pages keep identical bytes when earlier text moves. Only
 * x/y/size are signed. href/transform and native page/resource associations are unchanged.
 * The tuple is source-independent metadata, never query or mutation authority.
 * The optional fixed call-boundary observer: setup(0), outlines(1), page/draws(2),
 * cleanup(3). Failure may skip stages; caller closes the last stage on return.
 * NULL observes nothing. Callback cannot affect admission and must not mutate
 * inputs. The backend supplies no clock, logging, allocation or per-item events. */
typedef void (*litryn_text_svg_observe_fn)(void *, unsigned);
litryn_result litryn_text_svg_fragment_observe(litryn_allocator, const litryn_text_display *,
                                               litryn_text_svg_limits, litryn_vector *,
                                               litryn_text_svg_work *, litryn_text_svg_observe_fn,
                                               void *);

/* A line of a publication's paint. The caller owns frame z/ID policy; painting validates each
 * line's page and that none is there twice. Global line/cluster IDs follow order, with original
 * logical ranges. */
typedef struct litryn_text_svg_line
{
    size_t display, line;
    size_t page;    /* The publication's page it stands on. */
    unsigned paint; /* The owning frame's position in its page's flattened tree. */
    unsigned flow;  /* Which of its page's flows it is of (LITRYN_PAGE_FLOWS). */
    /* Laid out but not output (a non-printing layer's, LANGUAGE §12): the PDF and the
     * standalone page keep its place and write none of its glyphs, rules, text or links, so
     * nothing tags it. The editor's pages paint it. */
    bool omitted;
    /* Part `display`'s line `line` painted again, where the next of the limits' repeats puts it
     * (a table's header or footer row repeated after a break, LANGUAGE §8): its glyphs and
     * rules moved there, generated, so no link is made of it and only an untagged artifact is. */
    bool repeated;
    /* The box a gradient colour of its text spans (LANGUAGE §12 "a gradient spans its object's
     * bounding box"): the frame it stands in, left, top, right and bottom, in its glyphs' own
     * coordinates. Read only for gradient text. */
    litryn_layout_unit box[4];
} litryn_text_svg_line;

/* Already materialized paint records, interleaved before the specified global line. page/line
 * order must be monotonic; each paint's source index is its own on its page. OPEN and CLOSE
 * bracket one group's composition scope and balance on each page; MASK_OPEN and MASK_CLOSE bracket
 * the definition of a mask the next OPEN names. These carry paint diagnostics only, never source or
 * editing authority. */
/* What an image record's file is (litryn_text_svg_image.format). */
typedef enum litryn_text_svg_format
{
    LITRYN_TEXT_SVG_PNG,
    LITRYN_TEXT_SVG_JPEG,
    LITRYN_TEXT_SVG_PDF,
    /* A TIFF: PDF decodes `encoded` (tiff.h) and writes its samples; SVG embeds `preview`. */
    LITRYN_TEXT_SVG_TIFF,
    /* A placed SVG's place: its drawing is the paint records after it. SVG writes an empty image
     * carrying the image's frame, window and rectangle, for the editor to find it by; PDF writes
     * nothing. */
    LITRYN_TEXT_SVG_DRAWING
} litryn_text_svg_format;

/* A placed PDF page's name as its preview box shows it: the file's last path segment. */
#define LITRYN_TEXT_SVG_NAME 64u

/* Borrowed from a validated immutable native image owner. The producer keeps the
 * resource alive; this serializer never acquires files or infers intrinsic size. */
typedef struct litryn_text_svg_image
{
    const unsigned char *encoded;
    size_t bytes;
    const unsigned char *rgba; /* Same admitted resource; PDF only, straight alpha. */
    size_t pixel_bytes;
    uint32_t width, height;
    litryn_text_svg_format format;
    /* A JPEG: SVG embeds its bytes as image/jpeg and PDF as DCTDecode, in DeviceGray (1
     * component), DeviceRGB (3) or DeviceCMYK (4), inverted by its Decode array when its samples
     * are (an Adobe marker's); rgba is then not read. */
    bool inverted;
    unsigned components;
    bool rgb; /* Three components read untransformed: PDF says ColorTransform 0. */
    /* A PNG's or JPEG's orientation and colour statement (image_colour.h): output shows the stored
     * pixels turned by the orientation, an exact matrix (SVG's <image> with image-orientation:
     * none, so a browser does not turn them again), in the colour space it states. Zero-filled
     * is orientation 1 in the samples' device space. */
    litryn_image_colour colour;
    /* A PDF's page `pdf_page` (from 1) with its box `pdf_box` (pdf.h's litryn_pdf_box), the file
     * being `encoded`, all `bytes` of it: PDF output places the page as a form XObject, its
     * objects copied; SVG, and so the preview, which renders no PDF, draws the box with `name`
     * (NUL-terminated), the page and a notice that the page paints in PDF output only. */
    unsigned pdf_page, pdf_box;
    /* A shadow's or a glow's pixels (LANGUAGE §5), a PNG from paint itself (effect_raster.h),
     * `rgba` not read: PDF writes its paint as one pixel and, as the soft mask, its own zlib
     * stream (litryn_effect_pixels_paint), and tells a reader to smooth the mask (/Interpolate
     * true), as a browser smooths every image. */
    bool interpolate;
    /* A TIFF's: the PNG of its pixels the owner made (raster_image.h), which SVG embeds, and
     * whether every pixel is opaque, so PDF writes no soft mask. */
    const unsigned char *preview;
    size_t preview_bytes;
    bool opaque;
    char name[LITRYN_TEXT_SVG_NAME];
    unsigned char digest[32];
    litryn_layout_unit clip[4], image[4];
} litryn_text_svg_image;

/* PDF output writes this PNG record's file's own compressed rows (an opaque, non-interlaced file:
 * grey, RGB or a palette), so it reads no decoded pixels (`rgba` may be NULL). */
bool litryn_text_svg_image_direct(const litryn_text_svg_image *image);

typedef enum litryn_text_svg_op
{
    LITRYN_TEXT_SVG_PAINT,
    LITRYN_TEXT_SVG_OPEN,
    LITRYN_TEXT_SVG_CLOSE,
    LITRYN_TEXT_SVG_MASK_OPEN,
    LITRYN_TEXT_SVG_MASK_CLOSE
} litryn_text_svg_op;

/* How Select takes a free object in text (litryn_text_svg_scope.free): not at all, by its place
 * alone (an artwork's use, a call, a path), or by its place and its size. */
enum
{
    LITRYN_TEXT_SVG_FREE_NONE,
    LITRYN_TEXT_SVG_FREE_MOVE,
    LITRYN_TEXT_SVG_FREE_SIZE
};

/* One group's composition: its own local map and effects, in processing order. A clip with no
 * segments clips everything. `mask` is the 1-based ordinal of a mask defined earlier on this page,
 * zero for none. Geometry is borrowed from the producer's immutable table, which must outlive
 * this record; a native scene owns its own copy. */
typedef struct litryn_text_svg_scope
{
    litryn_affine matrix;
    bool clipped;
    const litryn_path_segment *clip;
    size_t clip_count;
    bool clip_even_odd; /* The clip's rule is even-odd (a placed SVG's), else non-zero. */
    unsigned mask;
    int64_t opacity; /* Q31.32; one is opaque. */
    /* How the finished group composites into its backdrop, last (LANGUAGE §5): 0 normal, then
     * multiply, screen, overlay, darken, lighten, color-dodge, color-burn, hard-light,
     * soft-light, difference, exclusion, hue, saturation, color, luminosity (as
     * litryn_publishing_blend). */
    unsigned blend;
    /* A clipped scope holding a blended scope with no transparency group between them: SVG makes
     * every clipped group an isolated group (Compositing and Blending 3.2), so PDF makes this one
     * a transparency group too, and the blend sees the same backdrop in both. */
    bool isolated;
    /* Its PDF transparency group takes no colour space of its own, so it blends in its parent's:
     * the rectangle of a CMYK, Lab or spot ink a blurred shadow or glow fills through its pixels,
     * whose ink a DeviceRGB group would convert to RGB (SVG unaffected). */
    bool ink_group;
    /* A story's figure, for the editor to find: its story's id (a copy: the scene outlives the
     * graph that named it) and index, and one past that index in `figure`. */
    char figure_story_id[64];
    size_t figure_story, figure;
    /* An object in text, including a figure (EDITOR_APP "Objects in text"): one past its index
     * among the story's figures, of every kind, zero for any other scope and for a repeated
     * row's copy. SVG names it with the story's id, by which the editor selects it (EDITOR_APP
     * "Objects in text"); `free` says Select moves it (`anchor: free`), LITRYN_TEXT_SVG_FREE_*.
     * `made`: this document's source does not write it, a call made it (LANGUAGE §9) or another
     * file of the book writes it, so Select chooses it and moves nothing (`free` none); SVG says
     * so (`data-made`). */
    size_t object;
    unsigned char free;
    bool made;
} litryn_text_svg_scope;

/* A filled shape's gradient (LANGUAGE §5), spanning its bounding box: count zero for none, else
 * two or more stops at `stops`, borrowed from the record's producer, which keeps them while the
 * record is read, every stop's ink in one space. The angle is in degrees, counter-clockwise from
 * pointing right; a radial one reaches the corners. Positions are exact fractions from 0 to 1,
 * never decreasing. */
typedef struct litryn_text_svg_gradient
{
    size_t count;
    const litryn_gradient_stop *stops;
    bool radial, angle_negative;
    litryn_u64 angle_numerator, angle_denominator;
    /* Instead of the angle and the box: explicit geometry in the record's own units, relative to
     * its left and top, Q31.32 (a placed SVG's): a linear one from (geometry[0], geometry[1]) to
     * (geometry[2], geometry[3]), a radial one centred at (geometry[0], geometry[1]), the images
     * of its unit circle's x and y radii (geometry[2], geometry[3]) and (geometry[4],
     * geometry[5]): (r, 0) and (0, r) for a circle of radius r, else an ellipse (a placed SVG's
     * radial gradient under a map that keeps no circle). */
    bool placed;
    int64_t geometry[6];
} litryn_text_svg_gradient;

/* Gives a gradient spanning `box` (left, top, right, bottom, in a record's units) explicit
 * geometry relative to (left, top), as a placed SVG's is. */
void litryn_text_svg_gradient_span(litryn_text_svg_gradient *, const int64_t box[4], int64_t left,
                                   int64_t top);

/* The most segments a record's own outline holds: a rectangle with four rounded corners. */
#define LITRYN_TEXT_SVG_OUTLINE 10u

typedef struct litryn_text_svg_graphic
{
    size_t source, page, before_line;
    litryn_layout_unit left, top, right, bottom, stroke;
    /* The paint position plus one of the frame (a region, an artwork's text) whose own box,
     * column rules or paragraph boxes this record paints, else 0: the editor's page section lists
     * these sources by frame, so Layers' Hide takes a frame's paint with its text. No output
     * reads it. */
    size_t frame;
    litryn_text_svg_image image; /* encoded != NULL selects an image, not a shape. */
    /* A filled shape: `path` translated by left, top, with right, bottom its extent. An ellipse,
     * a rounded rectangle, a stroked rectangle or a run of a box's edges holds its own outline
     * instead, `outline`, when `path` is NULL. */
    const litryn_path_segment *path;
    size_t path_count;
    litryn_path_segment outline[LITRYN_TEXT_SVG_OUTLINE];
    size_t outline_count;
    litryn_text_svg_scope scope;       /* OPEN only. */
    litryn_text_svg_gradient gradient; /* A filled shape's, instead of rgb. */
    litryn_layout_unit miter;
    size_t dash_count;
    const litryn_layout_unit *dash;
    /* A figure's own line, whose element it is read in, on its page; SIZE_MAX where it is read in
     * none (a repeated row's copy, or one whose line is on no page), or where its line stands on
     * another page: an earlier one (figure_elsewhere -1) or a later one (1), and it is read in the
     * structure's element figure_tag (SIZE_MAX: none) before or after the page's lines. In a native
     * scene's records it is the line's number in its own text, the figure_text-th. */
    size_t figure_line, figure_tag, figure_text;
    size_t in_text_logical;
    size_t page_picture; /* One-based among the structure's final page_pictures tags, or zero. */
    litryn_text_svg_op op;
    unsigned rgb[3];
    /* What rgb previews (LANGUAGE §5), and whether this record's paint overprints: it prints
     * over what is under it instead of knocking it out, in the PDF; the screen does not show it. */
    litryn_ink ink;
    bool overprint;
    bool line;
    bool figure; /* Paints a story's figure, the one of figure_line; otherwise decoration. */
    /* A figure that is an object in its line's text (LANGUAGE §5): in_text_logical is its object's
     * first logical byte in figure_line's display, where a Figure span of the structure may hold
     * it; otherwise its line's element holds it. */
    bool in_text;
    /* Strokes its outline, `stroke` wide in `rgb`, instead of filling it: a rectangle's or an
     * ellipse's closed one, a path's, whose outlines may be open, or a run of a box's edges, open
     * and drawn along the edges' own lines. */
    bool outlined;
    /* A stroke's line (LANGUAGE §5), zero for butt caps, mitred joins, solid and centred: cap
     * and join as PDF numbers them; `align` 1 inside or 2 outside a closed outline, drawn twice
     * as wide and clipped to the outline (inside, non-zero) or to its outside (even-odd, within
     * its extent widened by four widths); `dash_count` positive lengths, on and off alternately,
     * an even number (an odd pattern written twice, LANGUAGE §5), at `dash`, borrowed from the
     * record's producer, which keeps them while the record is read. */
    unsigned char cap, join, align;
    /* A filled outline's rule is even-odd, else non-zero; a stroke's miter limit, Q31.32, zero
     * for the writer's own (4 for an outline). Both a placed SVG's. */
    bool even_odd;
    /* An arrowhead: its own closed outline, filled in its stroke's paint right after it (kind 4
     * in the editor's tuple, painted as a fill). */
    bool head;
    /* Not output, as an omitted line: the PDF and the standalone page leave the record out. An
     * omitted OPEN or MASK_OPEN takes everything up to its CLOSE with it, which the producer marks
     * too; the editor's pages paint it. */
    bool omitted;
    int figure_elsewhere; /* Of figure_line's line, as said there. */
} litryn_text_svg_graphic;

/* A stroke record's gradient (a line's, or a stroked outline's, its width, cap and alignment set)
 * given explicit geometry spanning the box its line paints: a line's ends and their caps, butt
 * ends half its width to either side, square ones as far again along it, round ones half its
 * width all round; an outline's bounds grown by half its width when centred, by its width when
 * aligned outside, and not at all inside. Its arrowheads take that same geometry, relative to
 * their own corners. */
void litryn_text_svg_stroke_span(litryn_text_svg_graphic *);

/* The document's print colour (LANGUAGE §5): its spot inks, which output names by their places
 * here, a colour's found by its digest: in the PDF each a /Separation with its fallback CMYK as the
 * tint transform; and the ICC profile its CMYK is in, which the PDF embeds as the output intent
 * that characterises DeviceCMYK (NULL bytes: none). Borrowed for the call. The SVG and HTML show
 * each colour's sRGB preview. */
typedef struct litryn_text_svg_inks
{
    const litryn_spot_ink *spots;
    size_t spot_count;
    const unsigned char *cmyk_profile;
    size_t cmyk_profile_length;
    /* PDF/X-4 (OUTPUT "PDF/X-4"), a tool setting, never the document's: NULL writes the
     * ordinary PDF. */
    const struct litryn_text_svg_pdfx *pdfx;
} litryn_text_svg_inks;

/* A page's output beyond its trim in layout units, each top, right, bottom, left (LANGUAGE
 * §7): its bleed (PDF's BleedBox) and its media's reach (MediaBox and CropBox, the standalone
 * SVG's viewport), its bleed or the document's slug, whichever is farther. None is negative. */
typedef struct litryn_text_svg_page_extent
{
    litryn_layout_unit bleed[4], media[4];
} litryn_text_svg_page_extent;

/* A publication to paint, borrowed for the call: its pages, its texts' lines on them in paint
 * order and what is drawn between the lines, opaque and no target of its text's. Its texts are
 * checked native framed displays of the same resources, each holding only the pages it stands on.
 * One with no text paints its pages and graphics; holding no font resource, its pages carry
 * limits.publication as their resource namespace too, as the inspection identity of such a
 * publication names them. storage_bytes includes temporary remapping and output growth; a failure
 * leaves what the painting gives as it was. */
typedef struct litryn_text_svg_publication
{
    const litryn_page_box *pages; /* One a page, as all the texts on it leave it. */
    size_t page_count;
    /* Each on its own pages, as it numbers them; one display may be several texts, each line of
     * each painted once. */
    const litryn_text_display *const *texts;
    size_t text_count;
    const litryn_text_svg_line *lines; /* By page, each page's in paint order. */
    size_t line_count;
    const litryn_text_svg_graphic *graphics;
    size_t graphic_count;
    const litryn_text_svg_inks *inks;
    const litryn_text_svg_page_extent *bleed; /* One a page; only a PDF or a page alone reads it. */
    size_t records; /* Bounds texts, pages, lines, clusters, draws and graphics together. */
} litryn_text_svg_publication;

/* A line's draws as its glyph run wrote them, relative to its first draw: its header's smallest x,
 * y, cluster and logical start less the first draw's (each at most it), its largest x and y less
 * the first draw's, and how many draws it has. Its records being relative to its header, these are
 * the same wherever the line stands, so a line moved whole reads its header and extent from its
 * first draw alone. draws 0: none. shaded: it holds gradient text. */
typedef struct litryn_text_svg_line_head
{
    litryn_u64 x, y, right, bottom;
    size_t cluster, logical, draws;
    bool shaded;
} litryn_text_svg_line_head;

/* The text a line's records were given where it last stood, and its head there. */
typedef struct litryn_text_svg_line_text
{
    const unsigned char *bytes;
    size_t length;
    litryn_text_svg_line_head head;
} litryn_text_svg_line_text;

/* A line with glyphs of a page painted: its records' text is the page's paint [start, end). What
 * a glyph run writes of them is relative to their line (OUTPUT, Glyph runs), so lines of one name
 * (litryn_run_record.names), zero for none, have one text wherever they stand. */
typedef struct litryn_text_svg_painted_line
{
    litryn_u64 name;
    size_t start, end;
    litryn_text_svg_line_head head;
} litryn_text_svg_painted_line;

typedef struct litryn_text_svg_glyph
{
    litryn_u64 face; /* litryn_font_face.value */
    litryn_u64 glyph;
} litryn_text_svg_glyph;

/* A page as litryn_text_svg_publication_pages painted it, all of it lent for the call. */
typedef struct litryn_text_svg_painted_page
{
    size_t page;                /* Of the publication given. */
    const unsigned char *paint; /* Its `<svg class="page">` element. */
    size_t paint_length;
    /* What its section says of its frames: `data-frames` and `data-frame-paints`. */
    const unsigned char *frames;
    size_t frames_length;
    /* What it draws, each once, ascending, a face by its number (litryn_font_resource.number), as
     * its paint has it. */
    const litryn_text_svg_glyph *glyphs;
    size_t glyph_count;
    /* Its lines with glyphs in paint order; none where glyphs are drawn one by one. */
    const litryn_text_svg_painted_line *lines;
    size_t line_count;
    const litryn_text_svg_graphic *graphics; /* The page's records, in order. */
    size_t graphic_count;
} litryn_text_svg_painted_page;

/* How the editor's pages are painted and handed over. */
typedef struct litryn_text_svg_paging
{
    /* One a page: its number in the document, which names what the page defines (a clip, a mask, a
     * gradient) and is nowhere else in its paint. */
    const size_t *numbers;
    /* Each page is compared on its own. Its local IDs need no document page number. */
    bool isolated;
    /* Takes each page as it is painted, in order; a failure ends the painting with it. */
    litryn_result (*page)(void *user, const litryn_text_svg_painted_page *);
    /* Optional: the text a line of this name was given before; false for none. It is written
     * instead of formatting its records again. With verify_copies they are formatted all the
     * same, and a text or a head that differs refuses. */
    bool (*line)(void *user, litryn_u64 name, litryn_text_svg_line_text *out);
    void *user;
    bool verify_copies;
    size_t copied_lines, drawn_lines; /* Output: lines written from such a text, and the others. */
    /* Optional call-boundary observer, as for litryn_text_svg_fragment_observe. */
    litryn_text_svg_observe_fn observe;
    void *observer;
} litryn_text_svg_paging;

/* What a PDF/X-4 file says beyond its pages: when it was made (CreationDate and ModDate, whole
 * seconds since 1970-01-01 UTC, from 0 to the end of 9999) and the document's identity as
 * litryn_text_svg_structure has it (title, author, description, keywords; UTF-8), here because a
 * publication with no story has no structure. X mode needs the CMYK profile (an output profile,
 * class `prtr`) and a title, each identity part valid UTF-8 that XML can carry, and refuses
 * (INVALID_ARGUMENT) otherwise: the host's located check (litryn_native_output_check) says why
 * first. It writes PDF 1.6, the version X-4 is based on, with the identification X-4 requires
 * (Info's /GTS_PDFXVersion and /Trapped, XMP metadata, a file identifier), every sRGB colour,
 * shading and image in the ICC sRGB profile (src/srgb_profile.h) and never DeviceRGB, no
 * /Interpolate true, no link annotation (X-4 admits none on the page) and no associated file. */
typedef struct litryn_text_svg_pdfx
{
    int64_t time;
    const unsigned char *identity[4];
    size_t identity_length[4];
} litryn_text_svg_pdfx;

/* Whether X mode can write the profile as its output intent: an ICC output profile (class
 * `prtr`) whose data space is CMYK, of a version X-4 takes (icc.h's litryn_icc_version_pdfx). */
bool litryn_text_svg_pdfx_profile(const unsigned char *profile, size_t length);
/* Whether X mode can write an image's own colour: no embedded ICC profile (sRGB is written as the
 * built-in profile), or one of a version X-4 takes. */
bool litryn_text_svg_pdfx_image(const litryn_text_svg_image *image);
/* Whether X mode can write an identity part into XMP: valid UTF-8 holding no character XML 1.0
 * excludes (controls other than tab, line feed and carriage return; U+FFFE, U+FFFF). */
bool litryn_text_svg_pdfx_text(const unsigned char *text, size_t length);

/* The editor's pages, each painted and handed over by itself: the publication holds the pages
 * wanted alone, numbered from zero, with the lines, graphics and repeats on them, a repeated row
 * (litryn_text_svg_line.repeated) given its place in the limits. Its texts may
 * hold other pages; none of its lines may be a pending one. Each JPEG or PNG file placed (not an
 * effect's pixels) is a `<use>` of its one definition (litryn_text_svg_image_defined), each glyph
 * one of its outline's (litryn_text_svg_outline_definitions). A page's paint is a function of
 * what stands on it and of its number alone. */
litryn_result litryn_text_svg_publication_pages(litryn_allocator,
                                                const litryn_text_svg_publication *,
                                                litryn_text_svg_limits, litryn_text_svg_work *,
                                                litryn_text_svg_paging *);

/* What stands about the pages' paints in the document, each appended to a vector of bytes. The
 * outlines of `count` glyphs, ascending and each once, in one element, each face from the first of
 * `resources` that has one of its number: */
litryn_result litryn_text_svg_outline_definitions(litryn_vector *out,
                                                  const litryn_font_resources *const *resources,
                                                  size_t resource_count,
                                                  const litryn_text_svg_glyph *glyphs, size_t count,
                                                  litryn_text_svg_limits, litryn_text_svg_work *);
/* Whether a page places this record's picture by its definition, and that definition: an element
 * of its own, decided by the file's digest and size alone. */
bool litryn_text_svg_image_defined(const litryn_text_svg_image *);
litryn_result litryn_text_svg_image_definition(litryn_vector *out, const litryn_text_svg_image *);
/* The opening tag of page `number`'s section, at `spread` in its spread (NULL: none), with what
 * it says of its frames (litryn_text_svg_painted_page.frames); its end; and the paint of a page
 * nothing is set on yet: an empty one of its paper's size. */
litryn_result litryn_text_svg_page_open(litryn_vector *out, size_t number, litryn_u64 resources,
                                        const litryn_text_svg_spread_page *spread,
                                        const unsigned char *frames, size_t frames_length);
litryn_result litryn_text_svg_page_close(litryn_vector *out, bool overfull);
litryn_result litryn_text_svg_page_blank(litryn_vector *out, const litryn_page_box *box);

/* Everything of a page's records that its paint in the editor's form says, by value, appended to
 * `out`: equal bytes, equal paint. Each stands before a line counted from the page's first,
 * `first_line`. *defines is set where the paint defines something named by the page's number; the
 * bytes do not hold the number. */
litryn_result litryn_text_svg_graphics_key(const litryn_text_svg_graphic *graphics, size_t count,
                                           size_t first_line, litryn_vector *key, bool *defines);

/* What a reader of the PDF is told, already resolved by the producer; none of it paints.
 * Borrowed for the call. */
/* The structure types this output uses, all standard (ISO 32000-1 14.8.4). */
typedef enum litryn_text_svg_role
{
    LITRYN_TEXT_SVG_ROLE_P,
    LITRYN_TEXT_SVG_ROLE_H, /* H1 to H6 by level. */
    LITRYN_TEXT_SVG_ROLE_L,
    LITRYN_TEXT_SVG_ROLE_LI,
    LITRYN_TEXT_SVG_ROLE_LBL,
    LITRYN_TEXT_SVG_ROLE_LBODY,
    LITRYN_TEXT_SVG_ROLE_FIGURE,
    LITRYN_TEXT_SVG_ROLE_CAPTION,
    LITRYN_TEXT_SVG_ROLE_CODE,
    LITRYN_TEXT_SVG_ROLE_LINK,
    LITRYN_TEXT_SVG_ROLE_BLOCKQUOTE,
    /* A table (LANGUAGE §8): its caption is a Caption inside it, its header, body and footer
     * rows each a section of TRs, a header row's cells THs, every other cell a TD. */
    LITRYN_TEXT_SVG_ROLE_TABLE,
    LITRYN_TEXT_SVG_ROLE_THEAD,
    LITRYN_TEXT_SVG_ROLE_TBODY,
    LITRYN_TEXT_SVG_ROLE_TFOOT,
    LITRYN_TEXT_SVG_ROLE_TR,
    LITRYN_TEXT_SVG_ROLE_TH,
    LITRYN_TEXT_SVG_ROLE_TD,
    /* Maths (LANGUAGE §12), inline or an \\equation's: its TeX source is its /Alt. */
    LITRYN_TEXT_SVG_ROLE_FORMULA,
    /* A run of a paragraph in another language than the paragraph's, its /Lang. */
    LITRYN_TEXT_SVG_ROLE_SPAN,
    /* A footnote, read where its mark stands: the mark as its Lbl, then its paragraphs. */
    LITRYN_TEXT_SVG_ROLE_NOTE,
    LITRYN_TEXT_SVG_ROLE_COUNT
} litryn_text_svg_role;

/* One structure element, in logical order: an element follows its parent, and siblings read in
 * array order, except a link, a formula, a span or a note, which reads among its paragraph's text
 * by `key`. */
typedef struct litryn_text_svg_tag
{
    litryn_text_svg_role role;
    unsigned level;
    size_t parent;            /* SIZE_MAX: the document element. */
    size_t key;               /* A link's, formula's, span's or note's first logical byte. */
    const unsigned char *alt; /* NULL: none. UTF-8. */
    size_t alt_length;
    const unsigned char *language; /* NULL: the document's. ASCII. */
    size_t language_length;
    bool boxed;    /* A figure's place in line coordinates, or page coordinates for a page image. */
    bool page_box; /* When true, line names the page itself. */
    size_t line;
    litryn_layout_unit box[4]; /* left, top, right, bottom */
    /* A TH or TD: the rows and columns it spans (zero or one: one), written as Table attributes;
     * a TH is a column header. A cell holding no marked content is still read where its row is,
     * so the cells after it keep their columns. */
    unsigned row_span, column_span;
    /* A P that goes on from the paragraph before the block it follows, a block written inside its
     * paragraph (LANGUAGE §12): the block is its sibling, and this P is marked continuing, as
     * the user property `Continues`. */
    bool continues;
    /* An H's plain text, UTF-8, its bookmark's title (LANGUAGE §7: bookmarks come from
     * headings); NULL: no bookmark. */
    const unsigned char *title;
    size_t title_length;
    /* A Formula's MathML, UTF-8, its associated file (ISO 32000-2 14.13); NULL: none. */
    const unsigned char *mathml;
    size_t mathml_length;
} litryn_text_svg_tag;

typedef struct litryn_text_svg_link
{
    /* Ascending in display, then logical_start: one run of one child display's text. */
    size_t display, logical_start, logical_length;
    size_t tag;               /* Its Link element; SIZE_MAX in furniture, which has no structure. */
    const unsigned char *uri; /* External: uri_length bytes, encoded here as PDF requires. */
    size_t uri_length;
    const char *destination; /* Internal: a name in destinations; NULL for an external link. */
} litryn_text_svg_link;

/* A maths object of one child display's text (LANGUAGE §12), its item's clusters (one, or one
 * per piece and space of inline maths with breaks) painting the maths and reading as `text`, its
 * TeX source: its marked content carries it as /ActualText where it starts and an empty one on each
 * line it continues on, so a reader copies and finds the notation once rather than the object's
 * U+FFFC. Ascending in display, then logical_start, none overlapping. */
typedef struct litryn_text_svg_formula
{
    size_t display, logical_start, logical_length;
    size_t tag; /* Its Formula element; SIZE_MAX in furniture, which has no structure. */
    const unsigned char *text; /* UTF-8. */
    size_t text_length;
} litryn_text_svg_formula;

/* A run of one child display's text read under an element of its own, its own marked-content
 * sequence: a Span, or a footnote's mark under its Note's Lbl. Ascending in display, then
 * logical_start, none overlapping another; inside a link it is the link's child, and a formula
 * inside it is its own. */
typedef struct litryn_text_svg_span
{
    size_t display, logical_start, logical_length;
    size_t tag;
} litryn_text_svg_span;

/* A place a link can go: the start of a global line, wherever it paints; or, with line SIZE_MAX,
 * a place on page `page`: the whole page when `fit`, else the point (left, top) in Q31.32 inches
 * from the page's top left (a frame's). Names are unique. */
typedef struct litryn_text_svg_destination
{
    const char *name;
    /* What it names: the nearest element of this role that its line stands in; ROLE_COUNT where it
     * is none, but an equation, a text or a place on a page. */
    litryn_text_svg_role role;
    size_t line;
    size_t page;
    int64_t left, top;
    bool fit;
} litryn_text_svg_destination;

/* A page's label (LANGUAGE §7) for /PageLabels: style 'D', 'r', 'R', 'a' or 'A' with the
 * label's first `prefix_length` bytes its prefix; 'P' for a label written whole (symbols); 0 for
 * the prefix alone (numbering none). */
typedef struct litryn_text_svg_page_label
{
    char style;
    unsigned number;
    /* Its `length` bytes of UTF-8, however long, the first `prefix_length` its prefix: borrowed
     * from the structure's owner. */
    const char *label;
    size_t length, prefix_length;
} litryn_text_svg_page_label;

typedef struct litryn_text_svg_structure
{
    const size_t *logical; /* Every global line exactly once, in reading order. */
    const litryn_text_svg_link *links;
    size_t link_count;
    const litryn_text_svg_formula *formulas;
    size_t formula_count;
    const litryn_text_svg_span *spans;
    size_t span_count;
    const litryn_text_svg_destination *destinations;
    size_t destination_count;
    const litryn_text_svg_tag *tags;
    size_t tag_count;
    size_t page_pictures;    /* Final tags for pictures in the page tree, after the stories. */
    const size_t *line_tags; /* Per global line: its element, SIZE_MAX for furniture. */
    const unsigned char *language; /* The document's; NULL for none. ASCII. */
    size_t language_length;
    /* The document's identity, UTF-8: title, author, description (its Subject) and keywords;
     * written into the Info dictionary, the title shown as the window's (LANGUAGE §7). */
    const unsigned char *identity[4];
    size_t identity_length[4];
    /* One per page, or none; written only when some page is not numbered 1, 2, 3, ... */
    const litryn_text_svg_page_label *page_labels;
    size_t page_label_count;
} litryn_text_svg_structure;

/* The publication's output: its lines are any of its texts' lines, each at most once.
 * Vector PDF 1.7 from the identical checked paint projection, in each colour's own
 * space (OUTPUT, Print colour): sRGB as DeviceRGB, grey as DeviceGray, CMYK as
 * DeviceCMYK (with the profile as the output intent), Lab as /Lab (D50), a spot ink as its
 * /Separation and registration as /Separation /All; overprinting paint, and text in the built-in
 * black, under an ExtGState with /OP, /op and /OPM 1. Bleed has one nonnegative Q31.32-inch value
 * per authored page. TrimBox is the paper; MediaBox/CropBox/BleedBox extend it by that bleed. Text
 * is shown in embedded subset fonts in reading order, and tagged (OUTPUT, PDF fonts, PDF text
 * order and tagged profile), each heading read in it a bookmark. With inks->pdfx it is PDF/X-4 as
 * that struct says; no press certification is claimed. Resources and pixels are borrowed from
 * immutable native owners. No image decoding here. Same budgets and failure-atomic outputs as the
 * SVG backend.
 *
 * It is made some pages at a time, so that no more than those pages are held: begun for so many
 * pages, the next of them added again and again, and ended; the bytes are the same however the
 * pages are divided. A publication added holds its own pages, lines and graphics, numbered from
 * zero in it, and the structure given with it its own lines, links, spans, formulas and the texts
 * they count in, but all the document's elements, and then those of the pictures of its pages;
 * pages named by number (a destination's, a picture's) are the document's. The structure the PDF
 * ends with needs the elements, the identity, the language and the page labels. What inks, elements
 * and destinations point to lasts until the end. Every publication with text has the same font
 * resources. After a failure the PDF can only be destroyed; end leaves it so too. */
typedef struct litryn_text_svg_pdf litryn_text_svg_pdf;
litryn_result litryn_text_svg_pdf_begin(litryn_allocator, size_t pages,
                                        const litryn_text_svg_inks *, litryn_text_svg_limits,
                                        litryn_text_svg_pdf **);
litryn_result litryn_text_svg_pdf_add(litryn_text_svg_pdf *, const litryn_text_svg_publication *,
                                      const litryn_text_svg_structure *, litryn_text_svg_limits);
litryn_result litryn_text_svg_pdf_end(litryn_text_svg_pdf *, const litryn_text_svg_structure *,
                                      litryn_vector *, litryn_text_svg_work *);
void litryn_text_svg_pdf_destroy(litryn_text_svg_pdf *);
/* A page of that output as a standalone SVG with self-contained native outline/PNG resources.
 * Paper origin is unchanged; viewport includes authored bleed on every side. The same paint
 * projection, exact metadata and budgets. */
litryn_result litryn_text_svg_publication_page(litryn_allocator,
                                               const litryn_text_svg_publication *, size_t page,
                                               litryn_text_svg_limits, litryn_vector *,
                                               litryn_text_svg_work *);
/* Text as a shadow's or a glow's raster reads it (effect_raster.h): a display's faces, opened
 * once. A glyph's outline is the provider's, each coordinate through
 * litryn_effect_glyph_coordinate, so Q31.32 design units, y up, appended to `out`
 * (litryn_path_segment: MOVE, LINE, QUAD, CUBIC, CLOSE as drawn), at most
 * LITRYN_TEXT_SVG_GLYPH_SEGMENTS of them; an empty glyph appends none, and only where the font
 * says it is empty, as the writers check. Failure leaves `out` as it was. */
#define LITRYN_TEXT_SVG_GLYPH_SEGMENTS ((size_t)1 << 16)
typedef struct litryn_text_svg_outlines litryn_text_svg_outlines;
litryn_result litryn_text_svg_outlines_open(litryn_allocator, const litryn_text_display_view *,
                                            litryn_text_svg_outlines **);
void litryn_text_svg_outlines_close(litryn_text_svg_outlines *);
litryn_result litryn_text_svg_glyph_outline(litryn_text_svg_outlines *, litryn_u64 face,
                                            litryn_u32 glyph, litryn_vector *out);
/* The outline the writers fill for rule `rule` of the view the outlines were opened with (which
 * must outlive them), appended to `out` (litryn_path_segment) closed: its box (five segments), or
 * for the first piece of a bent rule (litryn_text_rule.bent) the outline of the pieces it joins,
 * nothing for a piece that continues one; `litryn_text_svg_rule_segments` counts them. */
litryn_result litryn_text_svg_rule_outline(litryn_text_svg_outlines *, size_t index,
                                           litryn_vector *out);
litryn_result litryn_text_svg_rule_segments(litryn_text_svg_outlines *, size_t index,
                                            size_t *count);
/* The least and greatest u of a Bezier segment's points (`p`, degree 1 to 3, degree + 1 (u, v)
 * pairs) whose v lies in [low, high], widened into *least and *most: its ends, where it crosses
 * either bound, and its turns in u, each where v is inside. A decoration skipping ink cuts across
 * each glyph from the least to the greatest u where its outline meets the line's band: a placed
 * SVG's (app/native_scene.c) and a text line's (litryn_text_rule) alike. */
void litryn_text_svg_band_reach(const double (*p)[2], size_t degree, double low, double high,
                                double *least, double *most);
#endif
