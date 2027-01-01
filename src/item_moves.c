#include "item_moves.h"
#include "inspection_capture.h"

static bool moves_by(litryn_text_move *m, unsigned kind, size_t by)
{
    if (!(m->known & 1u << kind))
    {
        m->known |= 1u << kind;
        m->by[kind] = by;
    }
    return m->by[kind] == by;
}

bool litryn_text_move_add(litryn_text_move *m, unsigned kind, size_t now, size_t was)
{
    return now == SIZE_MAX || was == SIZE_MAX ? now == was : moves_by(m, kind, now - was);
}

bool litryn_text_move_join(litryn_text_move *m, const litryn_text_move *a)
{
    for (unsigned k = 0; k < LITRYN_MOVES; ++k)
    {
        if ((a->known & 1u << k) && !moves_by(m, k, a->by[k]))
        {
            return false;
        }
    }
    return true;
}

/* Mapping `m` as the line that `w` reads has it: of a text spelled byte for byte the bytes that
 * stand there, whatever its other lines hold; of any other text or an object all. */
static litryn_text_mapping in_line(const litryn_item_walk *w, litryn_text_mapping m)
{
    const size_t end = m.logical_start + m.logical_length;
    if (m.role == LITRYN_TEXT_ITEM_TEXT && m.origin.length == m.logical_length)
    {
        const size_t from = m.logical_start > w->line ? m.logical_start : w->line;
        m.origin.start += from - m.logical_start;
        m.logical_start = from;
        m.origin.length = m.logical_length = (end < w->end ? end : w->end) - from;
    }
    return m;
}

/* Which ends of target t a mapping of it holds: 1 its start, 2 its end. */
static unsigned ends(const litryn_forward_target *t, const litryn_text_mapping *m)
{
    return (m->logical_start == t->logical_start ? 1u : 0u) |
           (m->logical_start + m->logical_length == t->logical_start + t->logical_length ? 2u : 0u);
}

/* Where the words of target t that mapping m of it shows are written: an object's construct, or
 * else the mapping's own bytes. */
static const litryn_authored_origin *written(const litryn_forward_target *t,
                                             const litryn_text_mapping *m)
{
    return t->kind == LITRYN_FORWARD_TARGET_OBJECT ? &t->marker_origin : &m->origin;
}

/* Whether target g, which mapping x holds, is the other side's target h, which mapping y holds,
 * moved: of one kind, all of its text its own on both sides or on neither, begun and ended there
 * alike, in its group moved, and written in as many bytes of the source. */
static bool target_moved(litryn_item_walk *now, const litryn_text_mapping *x, size_t g,
                         litryn_item_walk *was, const litryn_text_mapping *y, size_t h,
                         litryn_text_move *d)
{
    const litryn_forward_target a = litryn_forward_target_at(now->targets, &now->target, g);
    const litryn_forward_target b = litryn_forward_target_at(was->targets, &was->target, h);
    const litryn_authored_origin *from = written(&a, x);
    const litryn_authored_origin *to = written(&b, y);
    return a.kind == b.kind && a.parted == b.parted && ends(&a, x) == ends(&b, y) &&
           from->length == to->length &&
           litryn_text_move_add(d, LITRYN_MOVE_SOURCE, from->start, to->start) &&
           litryn_text_move_add(d, LITRYN_MOVE_GROUP,
                                litryn_forward_target_group(now->targets, &now->target, g),
                                litryn_forward_target_group(was->targets, &was->target, h));
}

/* Whether the captures read of mapping i, `x`, in its line what they read of the other side's
 * mapping j in its own, moved:
 * that it shows as many bytes, as far from its line's start, its component and the target it holds,
 * whose authority is then of one kind too (an input's words are a component's, the text's own no
 * component's), and of words with no target how they are given. */
static bool mapping_moved(litryn_item_walk *now, size_t i, const litryn_evaluated_mapping *x,
                          litryn_item_walk *was, size_t j, litryn_text_move *d)
{
    const litryn_evaluated_mapping y = litryn_evaluated_mapping_at(was->view, &was->mapping, j);
    const litryn_text_mapping shown = in_line(now, x->source);
    const litryn_text_mapping shown_was = in_line(was, y.source);
    const size_t g = litryn_forward_mapping_target(now->targets, &now->target, i);
    const size_t h = litryn_forward_mapping_target(was->targets, &was->target, j);
    return shown.logical_start - now->line == shown_was.logical_start - was->line &&
           shown.logical_length == shown_was.logical_length &&
           litryn_text_move_add(d, LITRYN_MOVE_COMPONENT, x->placed.component,
                                y.placed.component) &&
           litryn_text_move_add(d, LITRYN_MOVE_TARGET, g, h) &&
           (g != SIZE_MAX ? target_moved(now, &shown, g, was, &shown_was, h, d)
                          : litryn_inspection_words_given(now->view, &now->mapping, x) ==
                                litryn_inspection_words_given(was->view, &was->mapping, &y));
}

/* The first mapping that shows byte `at` of a walk's text. */
static size_t mapping_showing(litryn_item_walk *w, size_t at)
{
    size_t probes = 0;
    w->last = litryn_text_item_search(&w->view->records, &w->item, LITRYN_TEXT_ITEM_ENDS_PAST, at,
                                      w->last, &probes);
    return litryn_evaluated_item_at(w->view, &w->item, w->last).first_mapping;
}

/* Compare all mappings of the two lines one for one. Several mappings can contribute the
 * same ordinary space, even at the end of a line. Each side must exhaust that space. */
static bool shown_alike(litryn_item_walk *now, size_t start, size_t end, litryn_item_walk *was,
                        size_t was_start, litryn_text_move *move)
{
    size_t j = mapping_showing(was, was_start);
    for (size_t i = mapping_showing(now, start); i < now->view->mapping_count; ++i, ++j)
    {
        const litryn_evaluated_mapping x = litryn_evaluated_mapping_at(now->view, &now->mapping, i);
        if (x.source.logical_start >= end)
        {
            break;
        }
        if (j >= was->view->mapping_count || !mapping_moved(now, i, &x, was, j, move))
        {
            return false;
        }
    }
    return j == was->view->mapping_count ||
           litryn_evaluated_mapping_at(was->view, &was->mapping, j).source.logical_start >=
               was_start + (end - start);
}

bool litryn_items_moved(litryn_item_walk *now, size_t start, size_t length, litryn_item_walk *was,
                        size_t was_start, litryn_text_move *move)
{
    const bool broken = litryn_text_break_before(&now->view->records, &now->item, start);
    now->line = start;
    now->end = start + length;
    was->line = was_start;
    was->end = was_start + length;
    return litryn_text_break_before(&was->view->records, &was->item, was_start) == broken &&
           shown_alike(now, start, start + length, was, was_start, move);
}
