#ifndef LITRYN_TYPESETTING_WINDOW_H
#define LITRYN_TYPESETTING_WINDOW_H
#include "typesetting_rows.h"

/* What neither shaping's cluster at a cut inside a run may have: a cut there is not certified, or
 * its glyph says of the one before it that a line cannot end between the two, as a kerned pair's
 * does that is safe to concatenate, and that one may be another now. */
#define LITRYN_SHAPE_EDGE_HAZARDS \
    (LITRYN_TYPESETTING_UNSAFE_TO_CONCAT | LITRYN_TYPESETTING_UNSAFE_TO_BREAK)

/* A paragraph shaped again where its text changed: at each end it keeps the records of the text an
 * earlier shaping has as it is now, up to an edge where what stands on one side changes nothing on
 * the other. A run starts there, whose shaping reads of the text beside it only how the nearest
 * character that is no mark joins; or the shaper certified the cut inside a run, which the shaping
 * of the text between the edges must certify on its side too. A margin note joined with its text
 * is shaped in one buffer with it, and so was one the shaper did not set apart: no edge lies
 * where what such a note became could depend on the other side. */
typedef struct litryn_shape_edge
{
    litryn_shape_cut cut;              /* In the earlier shaping's numbers. */
    const litryn_typesetting_run *run; /* The one holding the cluster after the cut. */
    bool inside;                       /* Whether it starts before the cut. */
    /* The run the text after the cut was weighed against: `run` inside it, else the one before it,
     * NULL where that is a tab, an object or past a hard break, which no text goes on with. */
    const litryn_typesetting_run *before;
    /* Where text shaped up to the cut must end, a grapheme's end past it, for the shaper to say
     * something of the cut: the end of a buffer carries no flags. */
    size_t probe;
    size_t context_start, context_end; /* That run's (litryn_typesetting_context). */
} litryn_shape_edge;

/* The last edge at least `least` bytes before `limit`, before which a paragraph's text is as it
 * was. Here and below beside is the byte now next to that text, zero for none. False for none
 * but its start. */
bool litryn_shape_edge_before(const litryn_typesetting_view *, const litryn_typesetting_paragraph *,
                              size_t limit, size_t least, unsigned char beside,
                              litryn_shape_edge *out);
/* The first edge at least `least` bytes after `from`, from where on a paragraph's text is as it
 * was; false for none but its end. */
bool litryn_shape_edge_after(const litryn_typesetting_view *, const litryn_typesetting_paragraph *,
                             size_t from, size_t least, unsigned char beside,
                             litryn_shape_edge *out);

/* How much of a paragraph's text, from its start, decides the records of its text up to byte `to`
 * and the line breaks there, whatever the text goes on with: as far as an edge past them, and a
 * place apart (litryn_shape_apart), show. SIZE_MAX where it takes all of the text. */
size_t litryn_shape_decided(const litryn_typesetting_view *, const litryn_typesetting_paragraph *,
                            size_t to);

/* Appends the records between two cuts of an earlier shaping to those of one being made, its text
 * and items moved so far (modulo their widths): the runs starting there to `runs`, and the others
 * to `records`, by kind. Everything is numbered as the vectors number it, a cluster's run from one
 * (litryn_shape_part). */
litryn_result litryn_shape_copy(const litryn_typesetting_view *, const litryn_shape_cut *from,
                                const litryn_shape_cut *to, size_t bytes, size_t items,
                                litryn_vector *runs,
                                litryn_vector *const records[LITRYN_TYPESETTING_KINDS]);
#endif
