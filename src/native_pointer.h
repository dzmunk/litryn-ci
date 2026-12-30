#ifndef LITRYN_NATIVE_POINTER_H
#define LITRYN_NATIVE_POINTER_H
#include "native_edit.h"

/* A publication's text as a pointer finds it: what stands at a point of a page, by its inspection,
 * and the caret there, by its editing index. Both are borrowed, of one identity and prepared. */
typedef struct litryn_native_pointer
{
    const litryn_native_inspection *view;
    const litryn_native_edit *edit;
    litryn_inspection_identity identity;
    litryn_inspection_scratch scratch;
    size_t *components; /* Room for a hit's components, */
    size_t capacity;    /* and how many. */
} litryn_native_pointer;

typedef struct litryn_native_point
{
    size_t page;
    litryn_i64 x, y;
    size_t frame; /* The one whose lines alone count, at its own coordinates; SIZE_MAX for all. */
    bool nearest; /* Where nothing stands, what is nearest on the page. */
    /* A stop of the one text (its navigation group) that counts, SIZE_MAX for all: a selection
     * made in a text holds that text's places, whatever its pointer is over. */
    size_t within;
} litryn_native_point;

/* `work`: the visits of all it asked. */
typedef struct litryn_native_pointed
{
    litryn_inspection_hit hit;
    litryn_native_edit_hit caret;
    size_t work;
} litryn_native_pointed;

litryn_result litryn_native_pointer_find(const litryn_native_pointer *, litryn_native_point,
                                         litryn_native_pointed *);
/* The focus of a selection from stop `anchor` toward stop `focus`: that one in the anchor's text,
 * and for one in another the anchor's text's place nearest to it on its page, NONE where that page
 * shows none of the text. */
litryn_result litryn_native_pointer_focus(const litryn_native_pointer *, size_t anchor,
                                          size_t focus, litryn_native_edit_hit *);
#endif
