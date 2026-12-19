#ifndef LITRYN_TEXT_DECORATIONS_H
#define LITRYN_TEXT_DECORATIONS_H

#include "text_display.h"
#include "text_itemize.h"

/* A story's drawn decorations as the display takes them: struck, underlined and overlined pieces,
 * colours, text lines and strokes, each kind merged from the itemized pieces into sorted logical
 * intervals. Paint resolves decoration here; capture never reads typography. Each builds in two
 * passes of one merge rule (count, then fill the exact array) and allocates its result from `a`. */

/* Struck, underlined and overlined: the kinds litryn_text_strike_intervals scans at once. */
enum
{
    LITRYN_TEXT_STRIKE_KINDS = 3
};

/* What the contexts of a typography result draw at all: their decorations' bits, and whether
 * any is coloured (or overprints) or stroked; everything for a context it cannot read. */
typedef struct litryn_text_draws
{
    litryn_u32 decorations;
    bool colored, stroked;
} litryn_text_draws;

litryn_text_draws litryn_text_draws_of(const litryn_typography_result *t);

/* The pieces with each of `decorations`' bits, every kind in one scan. */
litryn_result
litryn_text_strike_intervals(litryn_allocator a, const litryn_text_itemization_view *v,
                             const litryn_u32 decorations[LITRYN_TEXT_STRIKE_KINDS],
                             litryn_text_display_strike *out[LITRYN_TEXT_STRIKE_KINDS],
                             size_t out_count[LITRYN_TEXT_STRIKE_KINDS]);

/* A drop cap's colour (LANGUAGE §4): its letters' bytes take its style's. */
typedef struct litryn_text_cap_color
{
    size_t start, end;
    litryn_u32 color;
    litryn_ink ink;
    litryn_u32 gradient; /* The colour's gradient (litryn_typography_values.gradient), or zero. */
    bool twin; /* A first line's text: each piece in its context's twin's colour instead. */
} litryn_text_cap_color;

/* Each drop cap with a style (LANGUAGE §4), in paragraph order: its letters' bytes and the
 * colour its style gives them; and around it each first line's styled text, whose pieces take
 * their contexts' twins' colours. NULL with neither. */
litryn_result litryn_text_cap_colors(litryn_allocator a, const litryn_text_itemization_view *v,
                                     const litryn_typesetting_result *shaped,
                                     litryn_text_cap_color **out, size_t *count);

/* Coloured logical bytes with one colour each, the caps' over the text's. Mappings arrive in byte
 * order, so equal adjacent colours merge and unequal ones may touch. */
litryn_result litryn_text_color_intervals(litryn_allocator a, const litryn_text_itemization_view *v,
                                          const litryn_text_cap_color *caps, size_t cap_count,
                                          litryn_text_display_color **out, size_t *out_count);

/* One kind of text line (`bit`: an underline, an overline or a strike) drawn as a line other
 * than the face's in the text's colour (LANGUAGE §5): equal adjacent lines merge, and unequal ones
 * may touch. */
litryn_result litryn_text_line_intervals(litryn_allocator a, const litryn_text_itemization_view *v,
                                         litryn_u32 bit, litryn_text_display_line **out,
                                         size_t *out_count);

/* Text-strokes (LANGUAGE §5, §6) as line spans: each span's paint is the colour it strokes in,
 * the text's where the stroke has none, and its ink says how it prints
 * (litryn_typography_stroke_printed); `set` & 1 its width (else 1pt), `join` its join where `set`
 * & 8. Equal adjacent strokes merge. */
litryn_result litryn_text_stroke_intervals(litryn_allocator a,
                                           const litryn_text_itemization_view *v,
                                           litryn_text_display_line **out, size_t *out_count);

#endif
