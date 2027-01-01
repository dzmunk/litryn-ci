/* What a built scene's stories say a reader is reading: the one structure the tagged PDF and the
 * reflowable HTML and EPUB read (OUTPUT "Tagged PDF profile", "HTML and EPUB"). */
#ifndef LITRYN_NATIVE_SCENE_STRUCTURE_H
#define LITRYN_NATIVE_SCENE_STRUCTURE_H

#include "native_scene_internal.h"
#include "native_semantics.h"

/* Some of a scene's pages painted on their own, ascending and none pending: numbered from zero as
 * they are listed, and their lines too. Without one (NULL) every page is, by the scene's numbers.
 */
typedef struct litryn_native_scene_pages
{
    const size_t *pages;
    size_t count, lines;
    size_t *slot;  /* Per page of the scene, 1 + its number here; zero for one left out. */
    size_t *first; /* Per page here, its first line here. */
} litryn_native_scene_pages;

/* Where line `line` of the scene, or the end of its page's, is among those painted; SIZE_MAX for
 * a page left out. */
static inline size_t litryn_native_scene_line_here(const litryn_native_scene_pages *w,
                                                   const litryn_page_rows *rows, size_t page,
                                                   size_t line)
{
    if (!w)
    {
        return line;
    }
    const size_t slot = page < rows->page_count ? w->slot[page] : 0;
    return slot ? w->first[slot - 1] + (line - rows->pages[page].first_line) : SIZE_MAX;
}

/* A document's structure, from its stories' semantic lists (litryn_native_semantics_lists). First
 * the document's (litryn_native_scene_structure_make): its elements in reading order, renumbered
 * across the stories (each non-furniture story's first is tag_base[story]), each Formula's MathML,
 * made from its TeX, and the places links can go. Then that of some pages of a scene of it
 * (litryn_native_scene_structure_pages): their texts' links, formulas and spans, their lines, and
 * where the elements and places are among them. It borrows the lists' bytes and the scene's labels:
 * valid while they live. A document with no line has neither elements nor places. */
typedef struct litryn_native_scene_structure
{
    litryn_allocator allocator;
    litryn_vector tags;         /* litryn_text_svg_tag: the scene's, then the pages' pictures. */
    size_t document_tags;       /* Those before the pictures. */
    litryn_vector boxes;        /* Of each element boxed on a line: itself and that line. */
    litryn_vector destinations; /* Each place's name, and the page and the line it leads to. */
    litryn_vector named;        /* size_t: the first place of each name, by their names. */
    litryn_vector mathml, links, formulas, spans;
    size_t *tag_base, *rank; /* Per child: its first element, and its place among those read. */
    size_t children;
    /* The pages': their lines, a page's in reading order, each line's element, and the places on
     * them. Their pictures come after `pictures_before` of earlier pages. */
    litryn_vector logical, line_tags, places;
    size_t pictures_before;
    litryn_text_svg_structure structure;
} litryn_native_scene_structure;

/* The document's part, of `s`, some of whose pages may be pending with `graph` (NULL where none
 * is), with its stories' `semantic` lists, one per child; of a repeated text's copies only what
 * places they name is read. LITRYN_ERROR_LIMIT when it takes `room` storage bytes or more (_bytes).
 * Failure leaves `out` holding nothing. */
litryn_result litryn_native_scene_structure_make(const litryn_native_scene *s,
                                                 const litryn_publishing *graph,
                                                 litryn_allocator allocator, size_t room,
                                                 const litryn_native_semantic_lists *semantic,
                                                 litryn_native_scene_structure *out);
/* And that of pages `w` of `s`, a scene of the same document, which follow one another, in place of
 * other pages'. `part` says which text of the paint each child is, SIZE_MAX for one left out, whose
 * lists are not read. */
litryn_result litryn_native_scene_structure_pages(litryn_native_scene_structure *,
                                                  const litryn_native_scene *s, size_t room,
                                                  const litryn_native_semantic_lists *semantic,
                                                  const size_t *part, const litryn_page_rows *rows,
                                                  const litryn_native_scene_pages *w);
/* Or, for an output of no pages, that of every text, by the children's numbers: what they hold, and
 * the places there are, each on a line of its own, numbered as the places are, in the element its
 * text's line is in, or the next after it that is in one. */
litryn_result litryn_native_scene_structure_texts(litryn_native_scene_structure *,
                                                  const litryn_native_scene *s, size_t room,
                                                  const litryn_native_semantic_lists *semantic);
/* Line i of those pages is now line_map[i], ascending, of `total`: the others, rows repeated among
 * them, read after them in no element. */
litryn_result litryn_native_scene_structure_renumber(litryn_native_scene_structure *, size_t room,
                                                     const size_t *line_map, size_t total);
/* The element figure `g` of the scene's paint is read in, SIZE_MAX for none: its line's, or the
 * Figure that its object in that line's text is. `part` as the pages' structure was made with, NULL
 * for that of every text. */
size_t litryn_native_scene_structure_figure(const litryn_native_scene_structure *,
                                            const litryn_native_scene *s,
                                            const litryn_native_semantic_lists *semantic,
                                            const size_t *part, const litryn_text_svg_graphic *g);
size_t litryn_native_scene_structure_bytes(const litryn_native_scene_structure *);
/* Lets everything go; a zeroed one holds nothing. */
void litryn_native_scene_structure_release(litryn_native_scene_structure *);

#endif
