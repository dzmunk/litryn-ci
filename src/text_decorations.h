#ifndef LITRYN_TEXT_DECORATIONS_H
#define LITRYN_TEXT_DECORATIONS_H

#include "litryn/vector.h"
#include "run_record.h"
#include "stage_work.h"
#include "text_itemize.h"
#include "typesetting.h"

/* What a text's lines are drawn in, read a paragraph at a time as they are painted
 * (litryn_run_paint.spans): struck, underlined and overlined pieces, colours, text lines and
 * strokes, each kind merged from the paragraph's itemized pieces into sorted logical intervals; and
 * the digits its numbers show, each by its glyph where it stands (litryn_typesetting_digits_of).
 * Only the last paragraph asked for is held, so what is read follows the lines that ask. Paint
 * resolves decoration here; capture never reads typography. */
typedef struct litryn_text_decorations
{
    const litryn_text_itemization_view *text; /* Borrowed, */
    litryn_typesetting_view shaped; /* with what tells its drop caps, first lines and digits. */
    bool drawn; /* Some context, drop cap or first line of the text draws any. */
    litryn_text_cursor at;
    size_t paragraph; /* The one whose spans are held; SIZE_MAX for none. */
    litryn_vector colors, strokes, pieces[LITRYN_RUN_DECORATIONS], lines[LITRYN_RUN_DECORATIONS];
    litryn_vector digits, held; /* litryn_run_digit; and the bytes a number shows. */
    /* Paragraphs read made, and their suppliers, mappings and numbers walked. */
    litryn_stage_count work;
} litryn_text_decorations;

/* For the text of `items`, shaped as `shaped`. Zero before, it is destroyed after a failure too. */
litryn_result litryn_text_decorations_init(litryn_text_decorations *, litryn_allocator,
                                           const litryn_text_itemization_view *items,
                                           const litryn_typesetting_result *shaped);
void litryn_text_decorations_destroy(litryn_text_decorations *);

/* The reader of its spans (litryn_text_decorations_spans); NULL for a text that draws none and has
 * no such digits. */
litryn_run_spans_fn litryn_text_decorations_reader(const litryn_text_decorations *);
litryn_result litryn_text_decorations_spans(void *decorations, size_t paragraph,
                                            litryn_run_spans *out);

#endif
