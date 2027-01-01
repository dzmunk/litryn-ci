/* A story's figures and objects as a presentation lists them: those that stand in the lines of its
 * text where the display has them, those that stand apart from their lines where layout stood
 * them. */
#include "native_layout_inputs.h"
#include "native_page_targets.h"
#include "page_geometry.h"
#include "text_object_place.h"
#include <stdlib.h>
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result try_status_ = (x); \
        if (try_status_ != LITRYN_OK) \
            return try_status_; \
    } while (0)

typedef struct figure_walk
{
    litryn_native_presentation *p;
    const litryn_publishing *publishing;
    litryn_text_itemization_view items;
    litryn_text_display_view display;
} figure_walk;

/* The measure of paragraph `i`'s text, as its layout took it. */
static litryn_layout_unit object_measure(const figure_walk *w, size_t i)
{
    return litryn_layout_inputs_at(w->p->inputs, i)->object_measure;
}

/* The object paragraph `i` is, as its figure says it; its reader adds where it stands. */
static litryn_result own_figure(figure_walk *w, size_t i, const litryn_text_paragraph *q,
                                litryn_native_figure *out)
{
    const litryn_text_paragraph_record *r = q->record;
    /* A generated figure holds its place with no source; one written in another file of the book
     * has its bytes there. */
    const bool own = litryn_authored_handle_is_valid(q->owner) && !q->marker_origin.source_entry;
    const litryn_quantity_length natural[2] = {r->object_width, r->object_height};
    litryn_quantity_length size[2];
    TRY(litryn_layout_share(r->object_share, object_measure(w, i), natural, size));
    *out = (litryn_native_figure){.line = SIZE_MAX,
                                  .paragraph = i,
                                  .width = size[0],
                                  .height = size[1],
                                  .shared = r->object_share.denominator != 0,
                                  .artwork = r->object_artwork,
                                  .sized = r->object_sized,
                                  .fit = r->object_fit,
                                  .align = r->object_align,
                                  .clip = r->object_clip,
                                  .anchored =
                                      (r->object_place & LITRYN_TYPOGRAPHY_OBJECT_ANCHORED) != 0,
                                  .free = (r->object_place & LITRYN_TYPOGRAPHY_OBJECT_FREE) != 0,
                                  .made = !own};
    memcpy(out->digest, r->object_digest, sizeof(out->digest));
    return litryn_held_text_copy(&w->p->names, r->object_resource, &out->resource);
}

/* And one written in a line of paragraph `i`. */
static litryn_result inline_figure(figure_walk *w, size_t i, const litryn_text_object_cursor *at,
                                   litryn_native_figure *out)
{
    const litryn_text_object *o = at->object;
    const litryn_quantity_length natural[2] = {o->width, o->height};
    litryn_quantity_length size[2];
    TRY(litryn_layout_share(o->share, object_measure(w, i), natural, size));
    *out = (litryn_native_figure){.line = SIZE_MAX,
                                  .paragraph = i,
                                  .width = size[0],
                                  .height = size[1],
                                  .shared = o->share.denominator != 0,
                                  .artwork = o->artwork,
                                  .sized = o->sized,
                                  .fit = o->fit,
                                  .align = o->align,
                                  .clip = o->clip,
                                  .anchored = true,
                                  .free = o->margin == LITRYN_TEXT_EDGE_FREE,
                                  /* One a call set in text has no source bytes, one written in
                                   * another file of the book has them there. */
                                  .made = !o->origin.length || o->origin.source_entry,
                                  .in_text = true,
                                  .logical = at->logical_start};
    memcpy(out->digest, o->digest, sizeof(out->digest));
    return litryn_held_text_copy(&w->p->names, o->resource, &out->resource);
}

/* An object on lines of its own that stands in them, at its line's top; one on a pending page is
 * listed for its number. */
static litryn_result own_object(figure_walk *w, size_t i, const litryn_text_paragraph *q)
{
    const litryn_text_paragraph_record *r = q->record;
    const size_t line = litryn_native_paragraph_line(&w->display, i);
    if (line == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    if (r->object_wrap.kind != LITRYN_PUBLISHING_WRAP_NONE)
    {
        /* Written last in its text, with no line after it to hang on, it takes its own line and
         * stands in it, as with no wrap, its wrap moving no text: listed (LANGUAGE "Problems and
         * their stand-ins"). */
        const litryn_publishing_problem last = {.outcome = LITRYN_PUBLISHING_UNSUPPORTED,
                                                .hint = LITRYN_PUBLISHING_HINT_WRAP_LAST,
                                                .origin = q->marker_origin};
        TRY(litryn_vector_append(&w->p->stand_ins, &last, 1));
    }
    litryn_native_figure figure;
    TRY(own_figure(w, i, q, &figure));
    figure.line = line;
    figure.unplaced = !litryn_text_display_line_exact(&w->display, line);
    if (r->object_nudged)
    {
        TRY(litryn_text_object_nudge(r->object_nudge, figure.nudge));
    }
    return litryn_vector_append(&w->p->figures, &figure, 1);
}

/* An object written in display line `l` of paragraph `i`, its cluster `c`. Checked apart from
 * composition: its cell is exactly its width and its line's box holds its height above the
 * baseline; the cell of one that stands apart is empty. */
static litryn_result inline_object(figure_walk *w, size_t i, size_t l,
                                   const litryn_glyph_geometry_line *line,
                                   const litryn_text_object_cursor *at,
                                   const litryn_text_display_cluster *c)
{
    const litryn_text_object *o = at->object;
    const litryn_layout_unit cell = c->geometry.inline_end - c->geometry.inline_start;
    litryn_text_object_stand stand;
    if (litryn_text_object_in_line(o, &stand))
    {
        return cell || !w->display.framed ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
    }
    litryn_layout_unit width = 0;
    litryn_layout_unit height = 0;
    litryn_native_figure figure;
    TRY(inline_figure(w, i, at, &figure));
    TRY(litryn_layout_from_length(figure.width, &width));
    TRY(litryn_layout_from_length(figure.height, &height));
    if (cell != width || line->baseline - line->block_start < height)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    figure.line = l;
    figure.in_line = true;
    figure.inline_start = c->geometry.inline_start;
    if (o->nudged)
    {
        TRY(litryn_text_object_nudge(o->nudge, figure.nudge));
    }
    if (line->turned && litryn_input_cell_turn(&w->items, i))
    {
        /* In a turned cell it turns with its text: its line turns as one rigid block, so its
         * cluster's glyph's turn maps its box too. */
        if (!c->geometry.glyph_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_text_draw d =
            litryn_text_display_draw_at(&w->display, c->geometry.first_glyph);
        const litryn_text_draw_style turn = litryn_text_display_style_at(&w->display, d.style);
        memcpy(figure.axes, turn.axes, sizeof(figure.axes));
        memcpy(figure.place, turn.place, sizeof(figure.place));
        memcpy(figure.anchor, turn.anchor, sizeof(figure.anchor));
    }
    return litryn_vector_append(&w->p->figures, &figure, 1);
}

/* One in line `l` of a pending page: listed, as an object on lines of its own there is, so that
 * an object's number is the same whatever pages are exact. */
static litryn_result pending_object(figure_walk *w, size_t i, size_t l,
                                    const litryn_text_object_cursor *at)
{
    litryn_text_object_stand stand;
    if (litryn_text_object_in_line(at->object, &stand))
    {
        return LITRYN_OK; /* Listed where layout stood it. */
    }
    litryn_native_figure figure;
    TRY(inline_figure(w, i, at, &figure));
    figure.line = l;
    figure.in_line = figure.unplaced = true;
    return litryn_vector_append(&w->p->figures, &figure, 1);
}

/* The objects written in the lines of paragraph `i` that stand in them (LANGUAGE §5), each where
 * its one cluster stands. Maths paints as its glyphs and rules, never as a figure. */
static litryn_result inline_objects(figure_walk *w, size_t i, const litryn_text_paragraph *q)
{
    for (litryn_text_object_cursor at =
             litryn_text_sequence_object(w->items.chunks, q->logical_start);
         at.object && at.logical_start < q->logical_start + q->logical_length;
         litryn_text_object_next(&at))
    {
        const size_t l = at.object->math
                             ? SIZE_MAX
                             : litryn_native_logical_line(&w->display, i, at.logical_start);
        if (l == SIZE_MAX)
        {
            continue;
        }
        if (!litryn_text_display_line_exact(&w->display, l))
        {
            TRY(pending_object(w, i, l, &at));
            continue;
        }
        const litryn_glyph_geometry_line line = litryn_text_display_line_at(&w->display, l);
        for (size_t k = line.first_cluster; k < line.first_cluster + line.cluster_count; ++k)
        {
            const litryn_text_display_cluster c = litryn_text_display_cluster_at(&w->display, k);
            if (c.logical_start == at.logical_start)
            {
                TRY(inline_object(w, i, l, &line, &at, &c));
                break;
            }
        }
    }
    return LITRYN_OK;
}

/* A margin note that would leave its page is left out, marked where it would stand;
 * one on lines of its own written last in its text, with no line after it, stands beside its own
 * line: each listed (LANGUAGE "Problems and their stand-ins"). */
static litryn_result margin_problem(figure_walk *w, const litryn_text_layout_object *o,
                                    litryn_authored_origin origin)
{
    litryn_publishing_problem unfit = {.outcome = LITRYN_PUBLISHING_UNSUPPORTED,
                                       .hint = LITRYN_PUBLISHING_HINT_MARGIN_NOTE,
                                       .origin = origin};
    if (o->left_out)
    {
        unfit.marked = true;
        unfit.mark_owner = SIZE_MAX;
        unfit.mark_page = o->page;
        unfit.mark_frame = o->frame;
        memcpy(unfit.mark, o->box, sizeof(unfit.mark));
    }
    return litryn_vector_append(&w->p->stand_ins, &unfit, 1);
}

/* An object that stands apart from its lines, where layout stood it. */
static litryn_result apart_object(figure_walk *w, const litryn_text_layout_object *o)
{
    const litryn_text_paragraph q = litryn_text_paragraph_get(&w->items, o->paragraph);
    litryn_native_figure figure;
    litryn_authored_origin origin = q.marker_origin;
    bool last = false;
    if (q.record->object)
    {
        TRY(own_figure(w, o->paragraph, &q, &figure));
        last = (q.record->object_place & LITRYN_TYPOGRAPHY_OBJECT_MARGIN) &&
               !litryn_input_goes_on(&w->items, o->paragraph);
    }
    else
    {
        const litryn_text_object_cursor at =
            litryn_text_sequence_object(w->items.chunks, q.logical_start + o->at);
        if (!at.object || at.logical_start != q.logical_start + o->at)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(inline_figure(w, o->paragraph, &at, &figure));
        origin = litryn_text_object_origin(&at);
    }
    if (o->left_out || last)
    {
        TRY(margin_problem(w, o, origin));
    }
    if (o->left_out)
    {
        return LITRYN_OK;
    }
    const litryn_text_display_view *d = &w->display;
    figure.line = o->line == SIZE_MAX ? SIZE_MAX : litryn_text_display_source_line(d, o->line);
    figure.apart = true;
    figure.page = (litryn_text_page){o->page};
    figure.frame = (litryn_text_frame){o->frame};
    figure.left = o->box[0];
    figure.top = o->box[1];
    figure.displaced = figure.line == SIZE_MAX || !litryn_text_display_line_exact(d, figure.line) ||
                       litryn_text_display_line_frame(d, figure.line) != o->frame;
    if (figure.displaced)
    {
        TRY(litryn_publishing_frame_box(w->publishing, o->frame, o->box, figure.page_box));
    }
    return litryn_vector_append(&w->p->figures, &figure, 1);
}

static int figure_order(const void *left, const void *right)
{
    const litryn_native_figure *a = left;
    const litryn_native_figure *b = right;
    return a->line != b->line ? (a->line < b->line ? -1 : 1)
           : a->logical != b->logical
               ? (a->logical < b->logical ? -1 : 1)
               : (a->paragraph > b->paragraph) - (a->paragraph < b->paragraph);
}

/* The figures in line order, those of one line as they are written, those of no line last; each
 * with how many that take a figure number come before it. */
static void order_figures(litryn_vector *figures)
{
    litryn_native_figure *all = figures->data;
    bool ordered = true;
    for (size_t k = 1; ordered && k < figures->length; ++k)
    {
        ordered = figure_order(&all[k - 1], &all[k]) < 0;
    }
    if (!ordered)
    {
        qsort(all, figures->length, sizeof(*all), figure_order);
    }
    size_t ordinal = 0;
    for (size_t k = 0; k < figures->length; ++k)
    {
        all[k].ordinal = ordinal;
        ordinal += !all[k].anchored;
    }
}

litryn_result litryn_native_collect_figures(litryn_allocator a, litryn_native_presentation *p,
                                            const litryn_document_result *document,
                                            const litryn_publishing *publishing)
{
    figure_walk w = {.p = p, .publishing = publishing};
    litryn_held_text_init(&p->names, a);
    TRY(litryn_vector_init(&p->figures, a, sizeof(litryn_native_figure),
                           _Alignof(litryn_native_figure)));
    if (!p->stand_ins.element_size)
    {
        TRY(litryn_vector_init(&p->stand_ins, a, sizeof(litryn_publishing_problem),
                               _Alignof(litryn_publishing_problem)));
    }
    TRY(litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &w.items));

    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &w.display));
    const unsigned held = LITRYN_TEXT_PART_OBJECT | LITRYN_TEXT_PART_INLINE;
    for (size_t i = litryn_text_sequence_find_paragraph(w.items.chunks, 0, held);
         i < w.items.paragraph_count;
         i = litryn_text_sequence_find_paragraph(w.items.chunks, i + 1, held))
    {
        const litryn_text_paragraph q = litryn_text_paragraph_get(&w.items, i);
        litryn_text_object_stand stand;
        if (!q.record->object)
        {
            TRY(inline_objects(&w, i, &q));
        }
        else if (!litryn_text_object_own(q.record, !litryn_input_goes_on(&w.items, i), &stand))
        {
            TRY(own_object(&w, i, &q));
        }
        else if (!w.display.framed)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const litryn_text_layout_object *apart = p->objects.data;
    for (size_t k = 0; k < p->objects.length; ++k)
    {
        TRY(apart_object(&w, &apart[k]));
    }
    order_figures(&p->figures);
    return LITRYN_OK;
}
