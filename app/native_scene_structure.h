/* What a built scene's stories say a reader is reading: the one structure the tagged PDF and the
 * reflowable HTML and EPUB read (OUTPUT "Tagged PDF profile", "HTML and EPUB"). */
#ifndef LITRYN_NATIVE_SCENE_STRUCTURE_H
#define LITRYN_NATIVE_SCENE_STRUCTURE_H

#include "native_scene_internal.h"
#include "native_semantics.h"

/* A scene's structure, made from its stories' semantic lists (litryn_native_semantics_lists) in
 * reading order: its tables, each allocated with `allocator`, and the structure that names them.
 * The tags are renumbered across the stories (each non-furniture story's first is tag_base[story]),
 * lines are the scene's global lines, and each Formula's MathML is made from its TeX. The structure
 * borrows the lists' bytes and the scene's labels: valid while they live. A scene with no line has
 * empty tables and a structure naming none of them. */
typedef struct litryn_native_scene_structure
{
    litryn_allocator allocator;
    /* Every global line in reading order, then each child's local line's global line (by its
     * first line, `first`): 2 * lines entries. */
    size_t *logical;
    litryn_text_svg_link *links;
    litryn_text_svg_destination *destinations;
    litryn_text_svg_tag *tags;
    size_t *line_tags;
    litryn_text_svg_formula *formulas;
    litryn_text_svg_span *spans;
    size_t *tag_base; /* Per child. */
    size_t logical_bytes, link_bytes, destination_bytes, tag_bytes, line_tag_bytes, formula_bytes,
        span_bytes, base_bytes;
    litryn_vector mathml;
    /* The tables' bytes, the MathML apart (its capacity). */
    size_t bytes;
    litryn_text_svg_structure structure;
} litryn_native_scene_structure;

/* Makes `out` for scene `s` with the stories' `semantic` lists (one per child) and `first`, each
 * child's first local line among all, within `room` storage bytes: LITRYN_ERROR_LIMIT when its
 * tables reach it or the MathML reaches what they leave. Failure leaves `out` holding nothing. */
litryn_result litryn_native_scene_structure_make(const litryn_native_scene *s,
                                                 litryn_allocator allocator, size_t room,
                                                 const size_t *first,
                                                 const litryn_native_semantic_lists *semantic,
                                                 litryn_native_scene_structure *out);
/* Lets everything `make` allocated go; a zeroed one holds nothing. */
void litryn_native_scene_structure_release(litryn_native_scene_structure *);

#endif
