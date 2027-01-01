#ifndef LITRYN_PAGE_PAINT_H
#define LITRYN_PAGE_PAINT_H
#include "native_pages.h"
#include "native_scene.h"

/* The pages of the editor's document (PUBLISHING "Serialization"): the outlines of what they
 * draw, the pictures they place, and each page's paint in its section. Immutable once made and
 * reference counted. The next one is made from it: a page whose paint follows from the same is
 * taken with it, wherever it stands now, and of a page painted again each line drawn before is
 * written from there. A line's name tells its fonts too (litryn_text_display_line_chunk). */
typedef struct litryn_page_body
{
    litryn_allocator allocator;
    size_t references;
    litryn_u64 resources; /* What its sections name (litryn_native_scene_sheets.resources). */
    bool glyph_runs;      /* Its glyphs are runs' records (litryn_text_svg_limits.glyph_runs). */
    litryn_rows pages;    /* What each paints. */
    /* What they draw, each glyph with how many pages draw it, ascending; and the pictures they
     * place, in the order of their first. */
    litryn_vector glyphs, pictures;
    /* const litryn_font_resources *, held: those its scene is set in, then of those before what a
     * page that keeps its paint was painted with, while the document has none of its number. */
    litryn_vector fonts;
    litryn_section_segment *definitions; /* The glyphs' outlines. */
    litryn_vector tags;                  /* Per page, its section's opening and what it says. */
    litryn_section_segment *end;         /* What follows the last page. */
    /* litryn_section_segment *: all of it in order, held by the above. */
    litryn_vector segments;
    size_t length; /* Their bytes. */
    /* Per page, unsigned char: bit 0, it is pending; bit 1, and has never been painted. */
    litryn_vector states;
    size_t blank; /* How many have never been. */
} litryn_page_body;

typedef struct litryn_page_body_request
{
    litryn_allocator scratch, store; /* The store outlives every holder of the body. */
    const litryn_native_scene *scene;
    litryn_text_svg_limits limits;
    const litryn_page_body *last; /* NULL for none. */
    bool verify;                  /* All of it is made, and what is taken must be the same. */
    litryn_text_svg_observe_fn observe;
    void *observer;
} litryn_page_body_request;

/* What a body took to make. */
typedef struct litryn_page_body_work
{
    size_t painted;                   /* Pages painted. */
    size_t drawn_lines, copied_lines; /* Their lines drawn, and written from a paint before. */
    litryn_text_svg_work svg;
} litryn_page_body_work;

litryn_result litryn_page_body_make(const litryn_page_body_request *request,
                                    litryn_page_body_work *work, litryn_page_body **out);
litryn_page_body *litryn_page_body_hold(litryn_page_body *);
/* NULL is ignored. */
void litryn_page_body_drop(litryn_page_body *);
#endif
