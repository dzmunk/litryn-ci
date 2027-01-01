/* What the writers share: the writer, its numbers and the paint vocabulary several use. */
#ifndef LITRYN_TEXT_SVG_INTERNAL_H
#define LITRYN_TEXT_SVG_INTERNAL_H

#include "deflate.h"
#include "font_opentype_internal.h"
#include "hash_slot.h"
#include "pdf.h"
#include "stop_table.h"
#include "text_svg.h"
#include <hb.h>
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

typedef struct entry
{
    litryn_u64 face;
    litryn_u32 glyph;
    size_t id; /* Dense first-use ordinal: PDF object numbers. */
} entry;

/* A range of draws in page order. A whole page or a piece spanning a whole
 * run can give its first uses in place of its draws. Translation, line
 * and style differences never change the face or glyph. */
typedef struct glyph_range
{
    const litryn_u64 *uses;
    size_t draws, count;
} glyph_range;

static inline glyph_range glyphs_from(const litryn_text_display_page_records *r, size_t at)
{
    if (!at && r->listed)
    {
        return (glyph_range){.draws = r->draw_count, .uses = r->uses, .count = r->use_count};
    }
    const litryn_text_display_piece *piece = litryn_text_display_piece_of(r, at, true);
    const litryn_run_record *run = piece->run;
    if (run->draw_count == piece->draw_count && !run->unlisted)
    {
        return (glyph_range){
            .draws = piece->draw_count, .uses = run->uses, .count = run->use_count};
    }
    return (glyph_range){.draws = piece->draw_count, .count = piece->draw_count};
}

/* One line's draws on a page as its glyph run writes them: [first, end), its header's smallest
 * x, y, cluster and logical start, its largest x and y, whether it holds gradient text, the text
 * its records were given where they last stood (`text`, NULL for none), and whether the head was
 * read from there too (copied). */
typedef struct line_head
{
    size_t first, end, line;
    litryn_i64 x, y, right, bottom;
    size_t cluster, logical;
    const unsigned char *text;
    size_t text_length;
    bool shaded, copied;
} line_head;

/* Faces and glyphs, each once: a table of `slots` entries, a power of two (none: NULL), at most
 * half of them used. */
typedef struct glyph_set
{
    entry *entries;
    size_t slots, count;
    litryn_text_svg_glyph *list; /* `slots / 2` of them: the set ascending (glyphs_listed). */
} glyph_set;

/* Where a glyph's outline meets the band of a line under or over it (rule_keep), seen from the
 * glyph's origin: the map of its design units, the band across [low, high] of what that gives, and
 * the least and greatest u the outline has there, least > most where it does not meet the band. */
typedef struct ink_crossing
{
    litryn_u64 face; /* 0 for none. */
    litryn_u32 glyph;
    double map[4], low, high, least, most;
} ink_crossing;

/* The crossings of one display asked for, each outline read once: a table of `slots` entries, a
 * power of two (none: NULL), at most half of them used, that may grow by `room` bytes; what reads
 * them; and the gaps they leave in the band asked for last, [least, most) across line `line` in the
 * line's own space (`inverse` from the page's), ascending. */
typedef struct ink_crossings
{
    ink_crossing *entries;
    size_t slots, count, room;
    hb_draw_funcs_t *draw;
    litryn_vector gaps; /* double[2] */
    bool read;          /* Whether there are any. */
    size_t line;
    litryn_layout_unit band[2];
    double inverse[6];
} ink_crossings;

typedef struct writer
{
    litryn_vector bytes;
    size_t handed; /* Bytes of pages handed over (litryn_text_svg_paging.page), no longer here. */
    size_t page_start; /* Where the page being painted starts in `bytes`. */
    litryn_text_svg_limits limits;
    litryn_text_svg_work work;
    int64_t draw_budget;
    size_t temporary_bytes;
    litryn_text_svg_observe_fn observe;
    void *observer;
    const litryn_text_svg_graphic *graphics;
    size_t graphic_count;
    /* While a text-stroke's outline is drawn (glyph_stroke_path): its glyph's transform, by which
     * each outline point is written in page coordinates; NULL otherwise. */
    const double *outline_matrix;
    /* While a form's outline is written (its /BBox, pdf_bbox): whether the points it writes are
     * gathered (bounding), and their box, x0 y0 x1 y1. */
    double bounds[4];
    size_t proof_page; /* SIZE_MAX unless exporting one standalone SVG page. */
    litryn_text_svg_paging *paging;
    /* The fonts whose numbers say which face is meant in what is written (face_written), NULL
     * where a face is its place among them. */
    const litryn_font_resources *numbered;
    /* Where what is to be drawn says its faces so: the fonts opened are these resources' one after
     * another, the first of a face's number its (font_place). NULL otherwise. */
    const litryn_font_resources *const *among;
    size_t among_count;
    /* The page being painted for it: its lines with glyphs, one a head
     * (litryn_text_svg_page_heads), and what it draws (litryn_text_svg_glyph, each once,
     * ascending). */
    litryn_text_svg_painted_line *painted;
    glyph_set glyphs; /* Those the outlines defined are of, or the page's being painted. */
    ink_crossings crossings;
    const litryn_text_svg_page_extent *bleed;
    const litryn_text_svg_line *order; /* Publications: each global line's owner. */
    /* Composition, per page: ordinals so a page's bytes stay its own in any publication. */
    size_t clip_ordinal, mask_ordinal, gradient_ordinal;
    /* SVG: the page's masks' regions (scope_regions), mask_slots[n] the n-th mask's in
     * mask_regions, while a page with masks is written (svg_mask_regions); NULL otherwise. */
    double *mask_regions;
    size_t *mask_slots;
    size_t mask_region_count, mask_slot_count;
    /* PDF: what is kept from the first page to the end (NULL otherwise), and, of the pages being
     * written at a time, the number of the first, from zero in the document. */
    struct pdf_file *file;
    size_t first_page;
    /* The page being written: its transparency groups' and masks' streams, from form first_form on,
     * and which of them its masks are. */
    litryn_vector *forms;
    size_t form_count, first_form, next_form;
    size_t *page_masks;
    size_t page_mask_count, page_mask_room;
    size_t stream_stack[64];
    size_t stream_depth;
    bool effect_stack[64];
    size_t effect_depth;
    size_t current_page, page_mcid, mask_depth;
    /* Of the pages written at a time. Sizes are in plan_sizes, in field order. */
    litryn_u32 *text_codes; /* Per cluster: what it reads as (pdf_file.texts), UINT32_MAX: none. */
    struct pdf_cluster_text *cluster_texts;
    size_t *line_scope; /* Per line: its innermost OPEN record, or SIZE_MAX. */
    /* Per record: the OPEN enclosing an OPEN, a figure's paint or a page picture's, or SIZE_MAX. */
    size_t *scope_parent;
    size_t *page_lines; /* Lines in reading order, page by page, as the pages count them. */
    size_t *page_cursor;
    size_t *graphic_names; /* Per record: the number of its image, stroke or shading. */
    size_t plan_sizes[7];
    /* The order text is written in (text_svg_pdf_order.c): one line's, one page's units, and
     * each line's place in reading order; order_capacity draws and units_capacity units. */
    struct pdf_line_order *line_order;
    struct pdf_unit *units, *units_spare;
    struct pdf_block *order_blocks;
    size_t *line_rank;
    size_t order_capacity, units_capacity, line_rank_count;
    const litryn_text_svg_structure *structure;
    const litryn_text_svg_inks *inks;
    const litryn_text_svg_pdfx *pdfx; /* PDF/X-4 (inks->pdfx), NULL otherwise. */
    /* Text in a gradient (LANGUAGE §5): each gradient and frame box its glyphs fill with, once,
     * in first-use order (text_shade_find); PDF names each /tg<n>, SVG defines each once a page. */
    struct text_shade *text_shades;
    size_t text_shade_count, text_shade_capacity;
    size_t text_shade_runs; /* Glyph runs (the editor's) that named a shade, numbering them. */
    /* The editor's paint: page head_page's lines in draw order (page_heads), each line's draws,
     * header and extent read once; head_view the display they are of. */
    struct line_head *heads;
    size_t head_count, head_capacity, head_page;
    const void *head_view;
    /* PDF: the compressor every generated stream and image's samples share (made at first use,
     * for the longest stream yet; deflate_bytes its memory), a stream being generated (body, while
     * body_open) and what it compresses to (deflated). */
    litryn_deflate *deflate;
    size_t deflate_bytes;
    litryn_vector body, deflated;
    litryn_result status;
    bool pdf;
    bool bounding;
    /* The editor's pages: a file's picture is placed by <use> of its one definition. */
    bool image_refer;
    bool body_open, staging;
} writer;

/* One gradient spanning one box, as a filled shape's would (a graphic record for the shading and
 * gradient writers, its geometry placed in page units), and where SVG last defined it. */
typedef struct text_shade
{
    litryn_text_svg_graphic g;
    size_t gradient;      /* The view's, plus one; zero in a PDF for one of pages written before. */
    litryn_gradient kept; /* In a PDF: the gradient, its stops in pdf_file.stops. */
    litryn_layout_unit box[4];
    size_t page, ordinal; /* SIZE_MAX page: not yet defined on any. */
    size_t run, position; /* The editor's: the glyph run naming it last, and its place there. */
} text_shade;

/* ---- What a PDF keeps (text_svg_pdf.c) ----
 * Every page is written in turn, and each number (an object's, an image's, a font's, a glyph's
 * code) is given at first use, so the file is the same however many pages are written at a time.
 * What a page names is written before it or gathered here; the shared resources, the fonts, the
 * structure tree, the destinations and the bookmarks are written at the end. */

/* Finding what a list keeps once: a table of `slots` places, a power of two, at most half of them
 * taken: what stands there is the list's `next` minus one (0: free). */
typedef struct pdf_slot
{
    litryn_u32 next, hash;
} pdf_slot;

typedef struct pdf_table
{
    pdf_slot *at;
    size_t slots, count;
} pdf_table;

/* Where an object is: at `offset` in the file, or value `index` of object stream `stream`. */
typedef struct pdf_place
{
    size_t offset, stream, index;
} pdf_place;

/* One link annotation: its object, its page, its element (SIZE_MAX for none) with its key in the
 * parent tree, and the next of its element's. */
typedef struct pdf_link
{
    size_t object, page, tag, key, next;
} pdf_link;

/* One marked-content sequence that is real content. Its reader finds it by MCID in its stream. */
typedef struct pdf_item
{
    size_t tag, key, page, mcid, form; /* form SIZE_MAX: the page's own stream. */
    size_t next_of_tag, next_of_form;
} pdf_item;

/* A transparency group or a mask: its object and its marked content. */
typedef struct pdf_form
{
    size_t object, first_item, last_item, mcids;
    bool mask, inked; /* inked: it paints in inks (litryn_text_svg_scope.ink_group). */
} pdf_form;

/* What has a number in the parent tree after the pages: a form or a link. */
typedef struct pdf_parent
{
    size_t index;
    bool link;
} pdf_parent;

/* An element as the pages place it: its content, its links and its elements, chained; where a
 * heading is first read (`page` SIZE_MAX: nowhere), at its least logical byte `start`; and a
 * figure's box in its page's user space. */
typedef struct pdf_tag
{
    size_t first_item, last_item, first_link, last_link;
    size_t first_child, last_child, next_child;
    size_t page, start;
    double at[2], box[4];
    bool boxed, used;
} pdf_tag;

/* A place links go to: on page `page`, the whole of it when `fit`. */
typedef struct pdf_destination
{
    const char *name;
    size_t page;
    double at[2];
    bool fit;
} pdf_destination;

/* A file's picture or a placed PDF page, written once: what tells it from others, its object and,
 * for a placed page, its size. */
typedef struct pdf_image
{
    litryn_text_svg_format format;
    bool interpolate;
    unsigned char digest[32];
    size_t bytes;
    unsigned pdf_page, pdf_box;
    size_t object;
    int64_t size[2];
} pdf_image;

/* One text a cluster reads as, in pdf_file.text_bytes. */
typedef struct pdf_text
{
    size_t at, length;
} pdf_text;

/* The object streams that objects which are not streams are gathered into (text_svg_pdf.c). */
enum
{
    PDF_PACK_OBJECTS = 128
};

typedef struct pdf_pack
{
    size_t stream;        /* The number of the one being gathered, zero while it is empty. */
    size_t open;          /* The object being written, zero for none. */
    bool open_stream;     /* It is a stream (pdf_stream_open). */
    bool packing;         /* Objects that are not streams are being packed. */
    litryn_vector values; /* The gathered values, back to back. */
    size_t ids[PDF_PACK_OBJECTS], ends[PDF_PACK_OBJECTS];
    size_t gathered; /* Values gathered: each one's object and where it ends in `values`. */
} pdf_pack;

typedef struct pdf_file
{
    size_t page_count, pages_written;
    litryn_vector objects; /* pdf_place: per object number, from 0, which is none. */
    pdf_pack pack;
    /* What the shared resources name so far, as they write it: graphics states, forms and images,
     * the shapes' shadings, the texts' (shades_written of the writer's text_shades). */
    litryn_vector states, xobjects, shadings, text_shadings;
    size_t state_count, stroke_count, shading_count, shades_written;
    litryn_stop_table stops; /* The texts' gradients' stops, whichever pages they are on. */
    bool stops_made;
    litryn_vector texts, text_bytes; /* pdf_text: each text a cluster reads as, once. */
    pdf_table text_table;
    litryn_vector images; /* pdf_image */
    pdf_table image_table;
    struct pdf_fonts *fonts;                    /* text_svg_pdf_fonts.c */
    litryn_vector forms, items, links, parents; /* pdf_form, pdf_item, pdf_link, pdf_parent. */
    litryn_vector page_items;                   /* size_t: per page, its first item. */
    litryn_vector tags;                         /* pdf_tag: the document's, then the pictures'. */
    litryn_vector pictures; /* litryn_text_svg_tag: the page tree's pictures, as pages come. */
    size_t document_tags;
    litryn_vector destinations; /* pdf_destination */
    /* The profiles (print colour and PDF/X-4): numbered at the start, zero for none. */
    size_t profile_object, srgb_object;
    /* What the paint used: overprinting states (/ov both inks, /ovf and /ovs one), Lab and
     * registration. */
    bool overprints, overprint_fill, overprint_stroke, lab, registration;
} pdf_file;

litryn_result litryn_text_svg_pdf_charge(writer *w, size_t bytes);
/* An array charged to the budget, NULL for none. */
litryn_result litryn_text_svg_pdf_array(writer *w, size_t count, size_t width, size_t alignment,
                                        void **out);
void litryn_text_svg_pdf_array_release(writer *w, void *array, size_t count, size_t width,
                                       size_t alignment);
/* Room for `more` elements after a charged list's, one element added, and the list freed. */
litryn_result litryn_text_svg_pdf_room(writer *w, litryn_vector *list, size_t more);
litryn_result litryn_text_svg_pdf_push(writer *w, litryn_vector *list, const void *element);
void litryn_text_svg_pdf_list_release(writer *w, litryn_vector *list);
/* *out is the place in its list of what is the same as `key`; where nothing is, the next place, as
 * many as the table has found before, which the caller then fills. */
typedef bool (*litryn_text_svg_pdf_same_fn)(const writer *w, size_t index, const void *key);
litryn_result litryn_text_svg_pdf_find(writer *w, pdf_table *t, litryn_u64 hash,
                                       litryn_text_svg_pdf_same_fn same, const void *key,
                                       size_t *out);
void litryn_text_svg_pdf_table_release(writer *w, pdf_table *t);

/* What one cluster reads as, before the texts are told apart. */
typedef struct pdf_cluster_text
{
    const unsigned char *text;
    size_t length;
} pdf_cluster_text;

typedef enum pdf_tj_state
{
    PDF_TJ_CLOSED,
    PDF_TJ_ARRAY,
    PDF_TJ_STRING
} pdf_tj_state;

/* Showing glyphs in a PDF text object (text_svg_pdf_fonts.c): what the stream has set inside the
 * one open, so each operator is written only where it changes. */
typedef struct pdf_show
{
    /* The block: SIZE_MAX none, else its kind (pdf_show_block), its shade and overprinting state.
     */
    size_t block, shade;
    unsigned overprint;
    pdf_tj_state tj;
    size_t resource, cluster;
    double size, scale, rise, x, m[6], origin[2];
    int64_t axes[4];
    litryn_u32 color;
    litryn_ink ink;
    litryn_text_pen pen; /* No width before the first stroked glyph. */
    /* A span replacing the text of the glyphs shown from the next on (a formula's): its text,
     * whether it is wanted, and whether it is open in the current text object. */
    const unsigned char *span_text;
    size_t span_length;
    bool span_wanted, span_open;
    bool placed; /* A text matrix is set: m (written), from origin (exact). */
    bool turned;
    unsigned char mode;
} pdf_show;

/* The blend modes' names, in litryn_text_svg_scope.blend order: CSS's, and PDF's (ISO 32000-1
 * 11.3.5), which define each the same way. */
#define BLEND_MODES 16u

/* Room a form's /BBox or a mask's region leaves past what it bounds in page space, an inch
 * (pdf_bbox, scope_regions). */
#define FORM_ROOM 1.0

/* One head per nonempty line in draw order, shared by the page's frame metadata and glyph runs.
 * Valid until the next page. */
litryn_result litryn_text_svg_page_heads(writer *w, const litryn_text_display_view *v, size_t p);
/* Frees them, and the lines they are handed over as. */
void litryn_text_svg_heads_release(writer *w);

litryn_result litryn_text_svg_append(writer *w, const char *s, size_t n);

void litryn_text_svg_gradient_geometry(const litryn_text_svg_graphic *g, double out[6]);

size_t litryn_text_svg_scope_forms(const litryn_text_svg_graphic *graphics, size_t count);

litryn_result litryn_text_svg_scope_regions(const writer *w, const litryn_text_display_view *v,
                                            size_t first, size_t end, size_t *masks,
                                            double *regions, size_t region_count);

void litryn_text_svg_mask_regions_release(writer *w);

litryn_result litryn_text_svg_ink_components(writer *w, const litryn_ink *ink);

litryn_result litryn_text_svg_pdf_color(writer *w, litryn_u32 rgb, const litryn_ink *ink,
                                        bool stroke);

/* What a PDF path or text is stroked with after it, inside a q ... Q: the pen's colour, width and
 * join, in user space. */
litryn_result litryn_text_svg_pdf_pen(writer *w, const litryn_text_pen *pen);

litryn_result litryn_text_svg_glyph_stroke_path(writer *w, hb_font_t **fonts, hb_draw_funcs_t *draw,
                                                const litryn_text_draw *d,
                                                const double transform[6]);

litryn_result litryn_text_svg_text_shade_find(writer *w, const litryn_text_display_view *v,
                                              litryn_u32 index, size_t line, size_t *out);

litryn_result litryn_text_svg_rules_through(writer *w, const litryn_text_display_view *v,
                                            hb_font_t **fonts, size_t page, size_t line,
                                            size_t *next);

litryn_result litryn_text_svg_emit(writer *w, const litryn_text_display_view *v, hb_font_t **fonts,
                                   hb_draw_funcs_t *draw);
/* The place among the fonts opened of a face said by its number (writer.among), and which of the
 * resources has it as what: SIZE_MAX, and NULL, for a face none of them has. */
size_t litryn_text_svg_font_place(const writer *w, litryn_u64 face,
                                  const litryn_font_resources **in, litryn_u32 *id);
/* The element holding the outlines of `count` glyphs, ascending and each once, their faces said by
 * numbers (writer.among) and their fonts open. */
litryn_result litryn_text_svg_outlines_element(writer *w, hb_font_t **fonts, hb_draw_funcs_t *draw,
                                               const litryn_text_svg_glyph *glyphs, size_t count);
void litryn_text_svg_glyphs_release(writer *w);
void litryn_text_svg_crossings_release(ink_crossings *known, litryn_allocator a);

litryn_result litryn_text_svg_pdf_numbers(writer *w, const double *values, size_t count);

size_t litryn_text_svg_page_masks(const litryn_text_svg_graphic *graphics, size_t count);

/* A marked-content sequence of a line's text (OUTPUT "Tagged PDF profile"): a link's words are
 * their own, under its element, and so is maths, under its Formula, read as its notation, and a
 * span's, under its own (a Span or a note's Lbl). SIZE_MAX names none. */
typedef struct pdf_key
{
    size_t link, formula, span;
} pdf_key;

/* The sequence cluster `cluster`, whose record is `c`, is shown in; false for one that reads as
 * nothing. */
bool litryn_text_svg_pdf_cluster_key(const writer *w, size_t cluster,
                                     const litryn_text_display_cluster *c, pdf_key *key);
bool litryn_text_svg_pdf_key_same(const pdf_key *a, const pdf_key *b);

/* A run of one line's glyphs shown in one sequence: [first, end) of its order, a formula's span
 * replacing its text opening at `span`; its key, the first byte of its first cluster and the
 * least of its clusters'; `reads` false for a line that reads as nothing, shown as decoration. */
typedef struct pdf_run
{
    pdf_key key;
    size_t first, span, end, logical, least;
    bool reads;
} pdf_run;

/* One line's order (litryn_text_svg_pdf_line_order): its shown draws as written, and its runs.
 * anchors, run_of and boxes are scratch, per draw of the line. Each holds order_capacity. */
typedef struct pdf_line_order
{
    size_t *order, *anchors, *run_of;
    pdf_run *runs;
    double *boxes;
    size_t count, run_count;
} pdf_line_order;

/* A placed line, its draws and clusters read through `r`. */
litryn_result litryn_text_svg_pdf_line_order(const writer *w, litryn_text_display_records_reader *r,
                                             const litryn_glyph_geometry_line *line,
                                             pdf_line_order *order);

/* A page's units (litryn_text_svg_pdf_page_order). The index names the graphic or the
 * display line. Rules [rule_first, rule_end) follow that line or stand alone at the end. */
enum
{
    PDF_UNIT_GRAPHIC,
    PDF_UNIT_LINE,
    PDF_UNIT_RULES
};

typedef struct pdf_unit
{
    unsigned kind;
    size_t index, rule_first, rule_end, key;
    double box[4];
} pdf_unit;

/* Page `page`'s units in the order they are written, its graphics from next_graphic and its rules
 * from next_rule; rank: each line's place in reading order. */
litryn_result litryn_text_svg_pdf_page_order(writer *w, const litryn_text_display_view *v,
                                             size_t page, size_t next_graphic, size_t next_rule,
                                             const size_t *rank, pdf_unit *units, size_t *count);
/* Scratch for a line and a page (after pdf_plan), and its release. */
litryn_result litryn_text_svg_pdf_order_plan(writer *w, const litryn_text_display_view *v);
void litryn_text_svg_pdf_order_release(writer *w);

/* PDF fonts (OUTPUT "PDF fonts"). Each glyph the pages about to be written show gets its font, its
 * code there and what it reads as, from which lines show (line_scope) and the clusters' texts
 * (text_codes). */
litryn_result litryn_text_svg_pdf_fonts_read(writer *w, const litryn_text_display_view *v,
                                             hb_font_t **fonts);
void litryn_text_svg_pdf_fonts_read_release(writer *w);
/* Whether the writer shows draw i in a font. */
bool litryn_text_svg_pdf_draw_shown(const writer *w, size_t draw);
/* Whether draw i reads as text (it shows its cluster's), and the box it paints in (a stroke's
 * miter included; empty, left above right, for one that paints nothing). */
bool litryn_text_svg_pdf_draw_reads(const writer *w, size_t draw);
litryn_result litryn_text_svg_pdf_draw_box(const writer *w, litryn_text_display_records_reader *r,
                                           size_t draw, double box[4]);
/* The fonts, once every page is written: each subset to what was shown, then the resources' names
 * for them. */
litryn_result litryn_text_svg_pdf_font_objects(writer *w, hb_font_t **fonts);
litryn_result litryn_text_svg_pdf_font_resources(writer *w);
void litryn_text_svg_pdf_fonts_release(writer *w, hb_font_t **fonts);
/* Show draw i, opening a text object (and its graphics state) as it needs; end closes
 * what is open. The state starts as {0} with block SIZE_MAX, outside any text object. */
litryn_result litryn_text_svg_pdf_show(writer *w, pdf_show *s,
                                       litryn_text_display_records_reader *r, size_t i,
                                       hb_font_t **fonts, hb_draw_funcs_t *draw_funcs);
litryn_result litryn_text_svg_pdf_show_end(writer *w, pdf_show *s);
/* The glyphs shown from the next until show_end read as `text` (ISO 32000-1 14.9.4): a span
 * inside their text object, continued, reading as nothing, in the next if paint closes it. */
void litryn_text_svg_pdf_show_span(pdf_show *s, const unsigned char *text, size_t length);
litryn_result litryn_text_svg_pdf_text_string(writer *w, const unsigned char *text, size_t length);
/* What text_svg_pdf.c writes objects with, for the font writer. */
litryn_result litryn_text_svg_pdf_take(writer *w, size_t count, size_t *first);
litryn_result litryn_text_svg_pdf_object(writer *w, size_t id);
litryn_result litryn_text_svg_pdf_reference(writer *w, size_t id);
litryn_result litryn_text_svg_pdf_generated(writer *w, const unsigned char *data, size_t count);
litryn_result litryn_text_svg_pdf_body_begin(writer *w);
litryn_result litryn_text_svg_pdf_body_end(writer *w);
bool litryn_text_svg_pdf_scope_hidden(const writer *w, size_t scope);
/* Text `text` of those clusters read as (pdf_file.texts), until the next is found. */
const unsigned char *litryn_text_svg_pdf_text(const writer *w, size_t text, size_t *length);
size_t litryn_text_svg_utf8_scalar(const unsigned char *bytes, size_t length, litryn_u32 *out);
bool litryn_text_svg_text_overprints(litryn_u32 color, const litryn_ink *ink);
extern const litryn_ink litryn_text_svg_black_ink;

/* The place of a spot ink among the document's (litryn_text_svg_inks), by which output names it;
 * an ink the document has not is INVALID_ARGUMENT. */
litryn_result litryn_text_svg_spot_place(const litryn_text_svg_inks *inks, const litryn_ink *ink,
                                         size_t *out);

/* A PDF of `pages` pages is begun, the next of them written from the writer's view, lines and
 * graphics, and it is ended, each page written; what it kept is freed in any case. The writer's
 * inks and limits stand throughout, and `fonts` are the same faces; the structure is the pages'
 * (litryn_text_svg_pdf_add), and at the end the document's. */
litryn_result litryn_text_svg_pdf_open_file(writer *w, size_t pages);
litryn_result litryn_text_svg_pdf_write_pages(writer *w, const litryn_text_display_view *v,
                                              hb_font_t **fonts, hb_draw_funcs_t *draw);
litryn_result litryn_text_svg_pdf_write_end(writer *w, hb_font_t **fonts);
void litryn_text_svg_pdf_close_file(writer *w, hb_font_t **fonts);

static inline litryn_result literal(writer *w, const char *s)
{
    return litryn_text_svg_append(w, s, strlen(s));
}

/* The decimal digits of n, written backwards to end two at a time; returns their start. */
static inline char *decimal(char *end, litryn_u64 n)
{
    static const char pairs[] =
        "00010203040506070809101112131415161718192021222324252627282930313233"
        "34353637383940414243444546474849505152535455565758596061626364656667"
        "6869707172737475767778798081828384858687888990919293949596979899";
    while (n >= 100)
    {
        const size_t k = (size_t)(n % 100) * 2;
        n /= 100;
        end -= 2;
        end[0] = pairs[k];
        end[1] = pairs[k + 1];
    }
    if (n >= 10)
    {
        const size_t k = (size_t)n * 2;
        end -= 2;
        end[0] = pairs[k];
        end[1] = pairs[k + 1];
    }
    else
    {
        *--end = (char)('0' + n);
    }
    return end;
}

static inline litryn_result integer(writer *w, litryn_u64 n)
{
    char b[20]; /* UINT64_MAX has twenty decimal digits. */
    const char *begin = decimal(b + sizeof(b), n);
    return litryn_text_svg_append(w, begin, (size_t)(b + sizeof(b) - begin));
}

static inline litryn_result signed_integer(writer *w, int64_t n)
{
    if (n < 0)
    {
        TRY(literal(w, "-"));
        return integer(w, (litryn_u64)(-(n + 1)) + 1);
    }
    return integer(w, (litryn_u64)n);
}

/* PDF's shortest form of a decimal with no exponent and no trailing zeros: without a whole part
 * of zero ("0.5" as ".5", "-0.5" as "-.5"; ISO 32000-1 7.3.3). */
static inline size_t pdf_short(char *text, size_t length)
{
    const size_t sign = length && text[0] == '-';
    if (length >= sign + 2 && text[sign] == '0' && text[sign + 1] == '.')
    {
        memmove(text + sign, text + sign + 1, length - sign - 1);
        --length;
    }
    return length;
}

static inline litryn_result number(writer *w, double n)
{
    if (w->status != LITRYN_OK)
    {
        return w->status;
    }
    litryn_text_svg_decimal result;
    w->status =
        w->pdf ? litryn_text_svg_pdf_number(n, &result) : litryn_text_svg_format_number(n, &result);
    if (w->status != LITRYN_OK)
    {
        return w->status;
    }
    return litryn_text_svg_append(w, result.bytes, result.length);
}

/* Point (x, y), written in a form's outline, widens the box gathered for its /BBox. */
static inline void bound(writer *w, double x, double y)
{
    if (!w->bounding)
    {
        return;
    }
    double *b = w->bounds;
    b[0] = x < b[0] ? x : b[0];
    b[1] = y < b[1] ? y : b[1];
    b[2] = x > b[2] ? x : b[2];
    b[3] = y > b[3] ? y : b[3];
}

static inline size_t slot(entry *entries, size_t count, litryn_u64 face, litryn_u32 glyph)
{
    size_t at = litryn_hash_slot(face * UINT64_C(11400714819323198485) ^ glyph, count - 1);
    while (entries[at].face && (entries[at].face != face || entries[at].glyph != glyph))
    {
        at = (at + 1) & (count - 1);
    }
    return at;
}

/* Whether a radial gradient's geometry (litryn_text_svg_gradient_geometry's) is a circle: its radii
 * (r, 0) and (0, r). Only a placed SVG's can be an ellipse; a circle is written without a map. */
static inline bool radial_round(const double geometry[6])
{
    return geometry[3] == 0 && geometry[4] == 0 && geometry[2] == geometry[5];
}

static inline double gradient_at(const litryn_text_svg_gradient *gradient, size_t i)
{
    return (double)gradient->stops[i].at.numerator / (double)gradient->stops[i].at.denominator;
}

/* Channel `c` (red, green, blue) of a stop's sRGB. */
static inline unsigned stop_channel(const litryn_gradient_stop *stop, size_t c)
{
    return stop->rgb >> (16 - 8 * c) & 0xffu;
}

/* A file's pixels: a JPEG's, PNG's or TIFF's. */
static inline bool pixel_file(const litryn_text_svg_image *im)
{
    return im->format == LITRYN_TEXT_SVG_JPEG || im->format == LITRYN_TEXT_SVG_PNG ||
           im->format == LITRYN_TEXT_SVG_TIFF;
}

/* A scope PDF paints as a transparency group: a mask, an opacity, a blend, or the isolation SVG
 * gives a clipped group with a blend inside. */
static inline bool scope_group(const litryn_text_svg_scope *scope)
{
    return scope->mask || scope->opacity != LITRYN_AFFINE_ONE || scope->blend || scope->isolated;
}

/* The rectangle an outside stroke's clip starts from (LANGUAGE §5): the outline's extent
 * widened by four widths on every side, beyond the miter of a stroke twice as wide at limit 4. */
static inline void stroke_room(const litryn_text_svg_graphic *g, litryn_path_segment out[5])
{
    const int64_t room = 4 * g->stroke;
    (void)litryn_path_rectangle_segments(g->left - room, g->top - room, g->right + room,
                                         g->bottom + room, out);
}

/* Glyph `glyph` of face value `face` drawn through `draw`, a variable face's instance at its
 * coordinates (font_resources.h); *status is the instance's opening. */
static inline bool draw_face_glyph(hb_font_t *const *fonts, litryn_u64 face, litryn_u32 glyph,
                                   hb_draw_funcs_t *draw, void *data, litryn_result *status)
{
    hb_font_t *base = fonts[litryn_font_face_id(face) - 1];
    hb_font_t *font = NULL;
    *status = litryn_font_opentype_instance(base, face, &font);
    if (*status != LITRYN_OK)
    {
        return false;
    }
    const bool ok = hb_font_draw_glyph_or_fail(font, glyph, draw, data);
    litryn_font_opentype_release(base, font);
    return ok;
}

/* Whether glyph d of style st is stroked (LANGUAGE §5, `text-stroke`): a pen, a size and an
 * outline. */
static inline litryn_result glyph_stroked(hb_font_t **fonts, const litryn_text_draw *d,
                                          const litryn_text_draw_style *st, bool *stroked)
{
    *stroked = false;
    if (!st->pen.width || !st->materialized_size)
    {
        return LITRYN_OK;
    }
    bool empty = false;
    TRY(litryn_font_opentype_empty(fonts[litryn_font_face_id(d->geometry.face.value) - 1],
                                   d->geometry.glyph, &empty));
    *stroked = !empty;
    return LITRYN_OK;
}

/* Whether glyph d is drawn at all: a space has no outline, and in a gradient fills nothing. */
static inline litryn_result glyph_inked(hb_font_t **fonts, const litryn_text_draw *d, bool *inked)
{
    bool empty = false;
    TRY(litryn_font_opentype_empty(fonts[litryn_font_face_id(d->geometry.face.value) - 1],
                                   d->geometry.glyph, &empty));
    *inked = !empty;
    return LITRYN_OK;
}

/* Whether a record strokes in a gradient (LANGUAGE §5): a line's, or an outline's stroke. */
static inline bool gradient_stroke(const litryn_text_svg_graphic *g)
{
    return g->op == LITRYN_TEXT_SVG_PAINT && g->gradient.count && (g->line || g->outlined) &&
           !g->image.encoded;
}

#endif
