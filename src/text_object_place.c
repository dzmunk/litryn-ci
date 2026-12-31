#include "text_object_place.h"

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

bool litryn_text_object_own(const litryn_text_paragraph_record *r, bool last,
                            litryn_text_object_stand *out)
{
    const unsigned place = r->object_place;
    const bool wraps = r->object_wrap.kind != LITRYN_PUBLISHING_WRAP_NONE;
    if (!r->object || (!(place & LITRYN_TYPOGRAPHY_OBJECT_BESIDE) && (!wraps || last)))
    {
        return false;
    }
    *out = (litryn_text_object_stand){
        .anchor = place & LITRYN_TYPOGRAPHY_OBJECT_OUTSIDE  ? LITRYN_TEXT_OBJECT_OUTSIDE
                  : place & LITRYN_TYPOGRAPHY_OBJECT_INSIDE ? LITRYN_TEXT_OBJECT_INSIDE
                  : place & LITRYN_TYPOGRAPHY_OBJECT_FREE   ? LITRYN_TEXT_OBJECT_FREE
                  : place & LITRYN_TYPOGRAPHY_OBJECT_TOP    ? LITRYN_TEXT_OBJECT_TOP
                  : place & LITRYN_TYPOGRAPHY_OBJECT_BOTTOM ? LITRYN_TEXT_OBJECT_BOTTOM
                                                            : LITRYN_TEXT_OBJECT_ABOVE,
        .align = place & LITRYN_TYPOGRAPHY_ALIGN_MASK,
        .width = r->object_width,
        .height = r->object_height,
        .nudge = r->object_nudged ? r->object_nudge : NULL,
        .wrap = &r->object_wrap};
    return true;
}

bool litryn_text_object_in_line(const litryn_text_object *o, litryn_text_object_stand *out)
{
    if (o->math || !litryn_text_edge_beside(o->margin))
    {
        return false;
    }
    *out = (litryn_text_object_stand){
        .anchor = o->margin == LITRYN_TEXT_EDGE_OUTSIDE  ? LITRYN_TEXT_OBJECT_OUTSIDE
                  : o->margin == LITRYN_TEXT_EDGE_INSIDE ? LITRYN_TEXT_OBJECT_INSIDE
                                                         : LITRYN_TEXT_OBJECT_FREE,
        .width = o->width,
        .height = o->height,
        .nudge = o->nudged ? o->nudge : NULL,
        .wrap = &o->wrap};
    return true;
}

/* A length small enough that no sum here overflows. */
static litryn_result bounded(litryn_quantity_length length, litryn_layout_unit *out)
{
    TRY(litryn_layout_from_length(length, out));
    return *out > INT64_MAX / 16 ? LITRYN_ERROR_LIMIT : LITRYN_OK;
}

litryn_result litryn_text_object_nudge(const litryn_quantity_length nudge[2],
                                       litryn_layout_unit out[2])
{
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_quantity_length magnitude = nudge[k];
        magnitude.absolute.negative = false;
        out[k] = 0;
        if (magnitude.absolute.numerator)
        {
            TRY(bounded(magnitude, &out[k]));
            out[k] = nudge[k].absolute.negative ? -out[k] : out[k];
        }
    }
    return LITRYN_OK;
}

/* A wrap's gap at edge `edge` (0 top, 2 bottom): zero unwritten. */
static litryn_result wrap_gap(const litryn_publishing_wrap *wrap, size_t edge,
                              litryn_layout_unit *out)
{
    *out = 0;
    return ((wrap->gap.set >> edge) & 1u) && wrap->gap.v[edge].absolute.numerator
               ? bounded(wrap->gap.v[edge], out)
               : LITRYN_OK;
}

/* An object with a wrap over the line after it or at its column's top or foot. Across, at its
 * column's start, centre or end by its `align`, one wider than the column at its start.
 * Down, its top gap below where the text before it ends in its column, else below the column's top,
 * and below the objects before it there that reach over some of its width, each its bottom gap
 * apart; at the column's top, below the objects there before it, each its bottom gap apart; at the
 * column's foot, above those there before it, each its top gap apart. */
static litryn_result column_place(const litryn_publishing_view *m,
                                  const litryn_text_object_stand *o,
                                  const litryn_text_object_lines *lines,
                                  litryn_text_object_reach_fn reach, void *user,
                                  const litryn_layout_unit size[2], litryn_text_object_place *out)
{
    const litryn_layout_unit *box = lines->own.box;
    litryn_layout_unit above;
    litryn_layout_unit below;
    TRY(wrap_gap(o->wrap, 0, &above));
    TRY(wrap_gap(o->wrap, 2, &below));
    unsigned align = o->align;
    if (align >= LITRYN_TYPOGRAPHY_ALIGN_OUTSIDE)
    {
        const bool left = litryn_publishing_page_definition_at(m->order, out->page)->side ==
                          LITRYN_PUBLISHING_SIDE_LEFT;
        const bool right = (align == LITRYN_TYPOGRAPHY_ALIGN_OUTSIDE) != left;
        align = right != o->right_to_left ? 2 : 0;
    }
    const litryn_layout_unit room = box[2] - box[0] - size[0];
    const bool at_right = (align == 2 && room > 0) != o->right_to_left;
    const litryn_layout_unit x = box[0] + (align == 1 && room > 0 ? room / 2 : at_right ? room : 0);
    out->box[0] = x;
    out->box[2] = x + size[0];
    litryn_layout_unit y = (lines->text_end == INT64_MIN ? box[1] : lines->text_end) + above;
    if (o->anchor != LITRYN_TEXT_OBJECT_ABOVE)
    {
        const bool top = o->anchor == LITRYN_TEXT_OBJECT_TOP;
        out->pile = top ? LITRYN_TEXT_OBJECT_PILE_TOP : LITRYN_TEXT_OBJECT_PILE_BOTTOM;
        const litryn_layout_unit before = reach(user, out, &lines->own);
        const litryn_layout_unit from = before != INT64_MIN ? before : top ? box[1] : box[3];
        y = top ? from : from - size[1];
        out->reach = top ? y + size[1] + below : y - above;
    }
    else
    {
        out->pile = LITRYN_TEXT_OBJECT_PILE_ABOVE;
        const litryn_layout_unit before = reach(user, out, &lines->own);
        y = before > y ? before : y;
        out->reach = y + size[1] + below;
        out->fits = y + size[1] <= box[3];
    }
    out->box[1] = y;
    return LITRYN_OK;
}

/* A free object: at the left edge of its anchor line's column and at that line's top, taking no
 * room. Its anchor line is the first of the paragraph after it where that stands on its page, else
 * its own. */
static litryn_result free_place(const litryn_publishing *p, const litryn_publishing_view *m,
                                const litryn_text_object_lines *lines,
                                litryn_text_object_place *out)
{
    const litryn_text_object_line *at =
        litryn_publishing_frame_at(m->order, lines->next.frame).page == out->page ? &lines->next
                                                                                  : &lines->own;
    litryn_publishing_column_box column;
    TRY(litryn_publishing_column_materialize(p, at->frame, at->column, &column));
    out->frame = at->frame;
    out->column = at->column;
    out->box[0] = column.left;
    out->box[1] = at->top;
    return LITRYN_OK;
}

/* A margin note: beside its anchor line, found as a free object's, in the margin of its page away
 * from the binding (`outside`) or towards it (`inside`); without a binding, outside is the right
 * margin and inside the left. One gutter (its frame's, else 4mm) from its frame's columns, its top
 * at the anchor line's, below the notes before it in that margin of that page and one gutter apart
 * from them, within its page: else it is left out. */
static litryn_result margin_place(const litryn_publishing *p, const litryn_publishing_view *m,
                                  const litryn_text_object_stand *o,
                                  const litryn_text_object_lines *lines,
                                  litryn_text_object_reach_fn reach, void *user,
                                  const litryn_layout_unit size[2], litryn_text_object_place *out)
{
    const litryn_publishing_frame *f = litryn_publishing_frame_at(m->order, out->frame).definition;
    if (!f->columns)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_column_box first;
    litryn_publishing_column_box last;
    TRY(litryn_publishing_column_materialize(p, out->frame, 0, &first));
    TRY(litryn_publishing_column_materialize(p, out->frame, f->columns - 1, &last));
    const litryn_publishing_page *page = litryn_publishing_page_definition_at(m->order, out->page);
    litryn_page_box paper;
    TRY(litryn_publishing_page_materialize(page, &paper));
    const litryn_quantity_length four_mm = {.absolute = {20, 127, false}, .em = {0, 1, false}};
    const litryn_quantity_length *written = &f->lengths[LITRYN_PUBLISHING_GUTTER];
    litryn_layout_unit gutter;
    TRY(litryn_layout_from_length(written->absolute.numerator ? *written : four_mm, &gutter));
    const bool outside = o->anchor == LITRYN_TEXT_OBJECT_OUTSIDE;
    const bool right = page->side == LITRYN_PUBLISHING_SIDE_LEFT ? !outside : outside;
    out->pile = right ? LITRYN_TEXT_OBJECT_PILE_RIGHT : LITRYN_TEXT_OBJECT_PILE_LEFT;
    litryn_layout_unit x = right ? last.right + gutter : first.left - gutter - size[0];
    litryn_layout_unit y = litryn_publishing_frame_at(m->order, lines->next.frame).page == out->page
                               ? lines->next.top
                               : lines->own.top;
    const litryn_layout_unit before = reach(user, out, &lines->own);
    if (before != INT64_MIN && y < before + gutter)
    {
        y = before + gutter;
    }
    out->box[0] = x;
    out->box[1] = y;
    out->reach = y + size[1];
    if (x >= 0 && x <= paper.paper_width - size[0] && y <= paper.body_bottom - size[1])
    {
        return LITRYN_OK;
    }
    out->left_out = true;
    const litryn_layout_unit end[2] = {x + size[0], y + size[1]};
    out->box[0] = x < 0 ? 0 : x > paper.paper_width ? paper.paper_width : x;
    out->box[2] = end[0] > paper.paper_width ? paper.paper_width : end[0] < 0 ? 0 : end[0];
    out->box[3] = end[1] > paper.paper_height ? paper.paper_height : end[1];
    return LITRYN_OK;
}

litryn_result litryn_text_object_place_at(const litryn_publishing *p,
                                          const litryn_text_object_stand *o,
                                          const litryn_text_object_lines *lines,
                                          litryn_text_object_reach_fn reach, void *user,
                                          litryn_text_object_place *out)
{
    litryn_publishing_view m;
    TRY(litryn_publishing_get(p, &m));
    if (lines->own.frame >= m.frame_count || lines->next.frame >= m.frame_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t page = litryn_publishing_frame_at(m.order, lines->own.frame).page;
    if (page >= m.page_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_layout_unit size[2];
    TRY(bounded(o->width, &size[0]));
    TRY(bounded(o->height, &size[1]));
    *out = (litryn_text_object_place){
        .page = page, .frame = lines->own.frame, .column = lines->own.column, .fits = true};
    TRY(o->anchor == LITRYN_TEXT_OBJECT_FREE ? free_place(p, &m, lines, out)
        : o->anchor == LITRYN_TEXT_OBJECT_OUTSIDE || o->anchor == LITRYN_TEXT_OBJECT_INSIDE
            ? margin_place(p, &m, o, lines, reach, user, size, out)
            : column_place(&m, o, lines, reach, user, size, out));
    if (out->reach > INT64_MAX / 4 || out->reach < -(INT64_MAX / 4))
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (out->left_out)
    {
        return LITRYN_OK;
    }
    if (o->nudge)
    {
        litryn_layout_unit nudge[2] = {0};
        TRY(litryn_text_object_nudge(o->nudge, nudge));
        out->box[0] += nudge[0];
        out->box[1] += nudge[1];
    }
    out->box[2] = out->box[0] + size[0];
    out->box[3] = out->box[1] + size[1];
    return LITRYN_OK;
}
