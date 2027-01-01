#ifndef LITRYN_ITEM_MOVES_H
#define LITRYN_ITEM_MOVES_H
#include "forward_targets.h"

/* Whether a line's text says what another capture's line did: for one whose paragraph was made
 * again (page_moves.h). */

/* What the numbers in a text's records count, each through the whole text. */
enum
{
    LITRYN_MOVE_LOGICAL,   /* The text's bytes. */
    LITRYN_MOVE_COMPONENT, /* The calls' components. */
    LITRYN_MOVE_TARGET,    /* The targets, */
    LITRYN_MOVE_GROUP,     /* and their groups. */
    LITRYN_MOVE_SOURCE,    /* The source's bytes. */
    LITRYN_MOVES
};

/* How far some records' numbers moved from another capture's, modular, one amount a kind: `known`
 * has bit 1 << kind where one of them holds such a number, and `by` is zero of the other kinds. */
typedef struct litryn_text_move
{
    unsigned known;
    size_t by[LITRYN_MOVES];
} litryn_text_move;

/* One more number, `now` and in the other capture `was` (SIZE_MAX for none): whether both or
 * neither hold one, and it moved as *m knows of its kind, which it now does. */
bool litryn_text_move_add(litryn_text_move *m, unsigned kind, size_t now, size_t was);
/* All that `a` knows added to *m: whether no kind moved by two amounts. */
bool litryn_text_move_join(litryn_text_move *m, const litryn_text_move *a);

/* A capture's text and targets, and where a walk forward through them stands, so that a line costs
 * what it holds: before the first read nothing but those is set, and `last` is SIZE_MAX. */
typedef struct litryn_item_walk
{
    const litryn_evaluated_snapshot *view;
    const litryn_forward_targets *targets;
    litryn_text_cursor item;
    litryn_evaluated_mapping_cursor mapping;
    litryn_forward_cursor target;
    size_t last;      /* The last item searched for, */
    size_t line, end; /* and where the line being read starts and ends. */
} litryn_item_walk;

/* Compare the sources of two lines displaying the same `length` bytes in matching clusters
 * (litryn_text_display_previous_page, litryn_text_display_read_origin). The first byte is `start`
 * in now and `was_start` in was. Both lines are nonempty. Every mapping contributing to those
 * bytes, a space's even across an end of the line, must agree up to the shifts accumulated in
 * *move. A forced break immediately before either line must also precede the other, since the
 * following line holds its cell. */
bool litryn_items_moved(litryn_item_walk *now, size_t start, size_t length, litryn_item_walk *was,
                        size_t was_start, litryn_text_move *move);
#endif
