#ifndef LITRYN_LINE_DISCRETIONARY_INTERNAL_H
#define LITRYN_LINE_DISCRETIONARY_INTERNAL_H
#include "line_discretionary.h"
/* Mechanism for composition's authorized automatic plan entries only. The
 * optimizer checks the immutable hyphenation result/index before calling the
 * composer. No logical SHY or base opportunity is fabricated here. */
litryn_result litryn_discretionary_automatic(litryn_allocator allocator,
                                             const litryn_line_discretionary_request *request,
                                             size_t word_start, size_t word_length,
                                             litryn_line_discretionary_report *out);

/* Composition-owned preparation/verification; not a new discretionary policy. */
typedef struct litryn_discretionary_context
{
    litryn_typesetting_view text;
    litryn_line_discretionary_policy_request policy;
    litryn_line_discretionary_outcome outcome;
    size_t ceiling;
} litryn_discretionary_context;

litryn_result litryn_discretionary_inspect(const litryn_line_discretionary_request *,
                                           bool automatic, size_t word_start, size_t word_length,
                                           litryn_discretionary_context *);
litryn_result litryn_discretionary_transform_build(litryn_allocator,
                                                   const litryn_line_discretionary_request *,
                                                   bool automatic, size_t word_start,
                                                   size_t word_length,
                                                   const litryn_line_discretionary_transform *,
                                                   litryn_line_discretionary_report *);
litryn_result litryn_discretionary_validate_transform(const litryn_discretionary_context *,
                                                      const litryn_line_discretionary_transform *,
                                                      litryn_line_discretionary_outcome *);

/* A tab stop's leader (LANGUAGE §4): generated display text, resolved and shaped left to right
 * as a discretionary's replacement is, but only in the tab's own face. */
typedef struct litryn_discretionary_leader
{
    const unsigned char *utf8; /* Valid UTF-8 with no control character. */
    size_t length;
    litryn_typesetting_key key;
    const char *family, *language;
    const unsigned char *features; /* key.features' bytes, NULL with none. */
    litryn_typesetting_face face;
    litryn_typesetting_script script;
    litryn_typesetting_resolve_font_fn resolve_font;
    void *font_user;
    litryn_typesetting_shape_fn shape;
    void *shape_user;
} litryn_discretionary_leader;

/* *found tells whether that face sets the leader, every glyph a real one; then wire (an
 * initialized vector of litryn_typesetting_shaper_glyph, cleared first) holds its glyphs in
 * order and *units_per_em the face's. */
litryn_result litryn_discretionary_shape_leader(const litryn_discretionary_leader *,
                                                litryn_vector *wire, litryn_u32 *units_per_em,
                                                bool *found);
#endif
