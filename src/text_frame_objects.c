/* The objects of a text that stand apart from its lines (LANGUAGE "Objects in text"): those the
 * composer sets the text around as it places them, and where each of them all stands once the text
 * is set. */
#include "text_layout_internal.h"
#include "text_object_place.h"
#include <stdlib.h>
#include <string.h>

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* An object of a paragraph, named by the byte it stands at from the paragraph's start, and where
 * it is written. */
typedef struct held_object
{
    size_t at;
    bool in_line;
    litryn_text_object_stand stand;
    litryn_authored_origin origin;
} held_object;

/* Whether no paragraph of its text comes after paragraph `i`, an object on lines of its own that
 * takes no room: with one after it, its line hangs on that one's first. */
static bool ends_text(const frame_composition *f, size_t i)
{
    const litryn_text_layout_frames *input = f->request->frames;
    return !(input->inputs_has & LITRYN_PARAGRAPH_HAS_INDENTS) ||
           !litryn_text_layout_input(input, i)->hanging_end;
}

/* The first object of paragraph `i` at or past its byte `at` that stands apart. */
static bool object_from(const frame_composition *f, size_t i, size_t at, held_object *out)
{
    const litryn_text_itemization_view *items = &f->context->items;
    const litryn_text_paragraph p = litryn_text_paragraph_get(items, i);
    const litryn_layout_unit measure =
        litryn_text_layout_input(f->request->frames, i)->object_measure;
    if (p.record->object)
    {
        *out = (held_object){.origin = p.marker_origin};
        const bool apart = !at && litryn_text_object_own(p.record, ends_text(f, i), &out->stand);
        out->stand.measure = measure;
        out->stand.right_to_left =
            litryn_typesetting_start_at(&f->context->shaped, i).base_level & 1u;
        return apart;
    }
    for (litryn_text_object_cursor o =
             litryn_text_sequence_object(items->chunks, p.logical_start + at);
         o.object && o.logical_start < p.logical_start + p.logical_length;
         litryn_text_object_next(&o))
    {
        if (litryn_text_object_in_line(o.object, &out->stand))
        {
            out->at = o.logical_start - p.logical_start;
            out->in_line = true;
            out->stand.measure = measure;
            out->origin = litryn_text_object_origin(&o);
            return true;
        }
    }
    return false;
}

/* Object `at` of paragraph `i`. */
static bool object_at(const frame_composition *f, size_t i, size_t at, held_object *out)
{
    return object_from(f, i, at, out) && out->at == at;
}

static bool in_margin(const litryn_text_object_stand *o)
{
    return o->anchor == LITRYN_TEXT_OBJECT_OUTSIDE || o->anchor == LITRYN_TEXT_OBJECT_INSIDE;
}

/* Whether the name (paragraph, at) stands before the other as written. */
static bool named_before(size_t paragraph, size_t at, size_t other, size_t other_at)
{
    return paragraph != other ? paragraph < other : at < other_at;
}

static int fixed_order(const void *left, const void *right)
{
    const litryn_publishing_anchor_wrap *a = *(const litryn_publishing_anchor_wrap *const *)left;
    const litryn_publishing_anchor_wrap *b = *(const litryn_publishing_anchor_wrap *const *)right;
    return named_before(a->paragraph, a->at, b->paragraph, b->at)   ? -1
           : named_before(b->paragraph, b->at, a->paragraph, a->at) ? 1
                                                                    : 0;
}

/* The object's row in the graph, which stands it where an earlier composition did; NULL for
 * none. */
static const litryn_publishing_anchor_wrap *fixed_at(const frame_composition *f, size_t paragraph,
                                                     size_t at)
{
    size_t low = 0;
    size_t high = f->fixed_count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        const litryn_publishing_anchor_wrap *w = f->fixed[middle];
        if (w->paragraph == paragraph && w->at == at)
        {
            return w;
        }
        if (named_before(w->paragraph, w->at, paragraph, at))
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return NULL;
}

litryn_result litryn_frame_fixed_objects(frame_composition *f, const litryn_publishing_view *model)
{
    const size_t story = f->request->frames->story;
    size_t count = 0;
    for (size_t k = 0; k < model->anchor_wrap_count; ++k)
    {
        const litryn_publishing_anchor_wrap *w = &model->anchor_wraps[k];
        count += w->story == story && w->frame < model->frame_count;
    }
    TRY(litryn_frame_allocate(f, count, sizeof(const litryn_publishing_anchor_wrap *),
                              _Alignof(const litryn_publishing_anchor_wrap *), (void **)&f->fixed));
    f->fixed_count = count;
    for (size_t k = model->anchor_wrap_count; count && k-- > 0;)
    {
        const litryn_publishing_anchor_wrap *w = &model->anchor_wraps[k];
        if (w->story == story && w->frame < model->frame_count)
        {
            f->fixed[--count] = w;
        }
    }
    if (f->fixed_count > 1)
    {
        qsort((void *)f->fixed, f->fixed_count, sizeof(*f->fixed), fixed_order);
    }
    /* One `above` its line that went on with its group, for want of room in the column before,
     * keeps the group from going back there. */
    for (size_t k = 0;
         k < f->fixed_count && !(f->request->frames->without & LITRYN_TEXT_LAYOUT_NO_WRAPS); ++k)
    {
        const litryn_publishing_anchor_wrap *w = f->fixed[k];
        const size_t floor = w->floor < f->flow.region_count ? w->floor : f->flow.region_count;
        if (!floor || w->group >= f->paragraphs)
        {
            continue;
        }
        if (!f->floors)
        {
            TRY(litryn_frame_allocate(f, f->fixed_count, sizeof(*f->floors),
                                      _Alignof(litryn_paragraph_start_region),
                                      (void **)&f->floors));
            f->flow.start_regions = f->floors;
        }
        size_t at = f->flow.start_region_count;
        while (at && f->floors[at - 1].paragraph >= w->group)
        {
            --at; /* Mostly none: their groups follow each other as they do. */
        }
        litryn_paragraph_start_region *given = &f->floors[at];
        if (at == f->flow.start_region_count || given->paragraph != w->group)
        {
            memmove(given + 1, given, (f->flow.start_region_count - at) * sizeof(*given));
            *given = (litryn_paragraph_start_region){.paragraph = w->group};
            ++f->flow.start_region_count;
        }
        given->region = floor > given->region ? floor : given->region;
    }
    return LITRYN_OK;
}

/* The run of frames holding the thread's region. */
static const struct frame_run *run_of_region(const frame_composition *f, size_t region)
{
    size_t low = 0;
    size_t high = f->run_count;
    while (high - low > 1)
    {
        const size_t middle = low + (high - low) / 2;
        if (f->runs[middle].region <= region)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    return &f->runs[low];
}

/* A line of the thread's region `region`, its top `top` there. */
static litryn_result region_line(const frame_composition *f, size_t region, litryn_layout_unit top,
                                 litryn_text_object_line *out)
{
    if (region >= f->flow.region_count || !f->run_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const struct frame_run *run = run_of_region(f, region);
    const size_t from = region - run->region;
    litryn_publishing_column_box box;
    TRY(litryn_publishing_column_materialize(f->request->frames->publishing,
                                             run->frame + from / run->columns, from % run->columns,
                                             &box));
    *out = (litryn_text_object_line){.frame = box.frame,
                                     .column = box.column,
                                     .top = box.top + top,
                                     .box = {box.left, box.top, box.right, box.bottom}};
    return LITRYN_OK;
}

/* Whether a pile is one column's, not its page's margin's. */
static bool column_pile(unsigned pile)
{
    return pile != LITRYN_TEXT_OBJECT_PILE_LEFT && pile != LITRYN_TEXT_OBJECT_PILE_RIGHT;
}

/* Of two objects `above` lines of one column, whether they reach over some width they share: the
 * later then stands below the other. */
static bool over(const litryn_layout_unit a[2], const litryn_layout_unit b[2])
{
    return a[0] < b[1] && b[0] < a[1];
}

static bool boxes_over(const litryn_layout_unit a[4], const litryn_layout_unit b[4])
{
    return over((const litryn_layout_unit[2]){a[0], a[2]},
                (const litryn_layout_unit[2]){b[0], b[2]});
}

/* Whether a fixed object written before (`paragraph`, `byte`) stands in the pile `at` names. */
static bool fixed_in(const litryn_publishing_anchor_wrap *w, const litryn_text_object_place *at)
{
    return w->pile == (unsigned)at->pile && w->page == at->page &&
           (!column_pile(w->pile) || (w->frame == at->frame && w->column == at->column));
}

/* The latest of the text's fixed objects before the name in the pile `at`; NULL for none. */
static const litryn_publishing_anchor_wrap *fixed_before(const frame_composition *f,
                                                         const litryn_text_object_place *at,
                                                         size_t paragraph, size_t byte)
{
    const litryn_publishing_anchor_wrap *latest = NULL;
    for (size_t k = 0; k < f->fixed_count; ++k)
    {
        const litryn_publishing_anchor_wrap *w = f->fixed[k];
        if (!named_before(w->paragraph, w->at, paragraph, byte))
        {
            break;
        }
        latest = fixed_in(w, at) ? w : latest;
    }
    return latest;
}

/* The objects of the text the composer has placed before the one it places now. */
typedef struct composed_before
{
    const frame_composition *f;
    const litryn_paragraph_object *before;
    size_t count;
    const litryn_paragraph_object *own;
} composed_before;

/* Whether the composer placed `o`, before the one it places now, in the pile `at` names. */
static bool composed_in(const composed_before *b, const litryn_paragraph_object *o,
                        const litryn_text_object_place *at)
{
    return o->pile == (unsigned)at->pile && o->page == at->page &&
           (!column_pile(o->pile) || o->region == b->own->region);
}

/* How far those `above` the lines of one column that `at` would reach over come. */
static litryn_layout_unit composed_above(const composed_before *b,
                                         const litryn_text_object_place *at)
{
    litryn_layout_unit reach = INT64_MIN;
    for (size_t i = b->count; i-- > 0 && b->before[i].last_page >= at->page;)
    {
        const litryn_paragraph_object *o = &b->before[i];
        reach = composed_in(b, o, at) && boxes_over(o->box, at->box) && o->reach > reach ? o->reach
                                                                                         : reach;
    }
    for (size_t k = 0; k < b->f->fixed_count; ++k)
    {
        const litryn_publishing_anchor_wrap *w = b->f->fixed[k];
        if (!named_before(w->paragraph, w->at, b->own->paragraph, b->own->at))
        {
            break;
        }
        reach =
            fixed_in(w, at) && boxes_over(w->box, at->box) && w->reach > reach ? w->reach : reach;
    }
    return reach;
}

static litryn_layout_unit composed_reach(void *user, const litryn_text_object_place *at,
                                         const litryn_text_object_line *own)
{
    const composed_before *b = user;
    (void)own;
    if (at->pile == LITRYN_TEXT_OBJECT_PILE_ABOVE)
    {
        return composed_above(b, at);
    }
    const litryn_paragraph_object *latest = NULL;
    for (size_t i = b->count; !latest && i-- > 0 && b->before[i].last_page >= at->page;)
    {
        latest = composed_in(b, &b->before[i], at) ? &b->before[i] : NULL;
    }
    const litryn_publishing_anchor_wrap *fixed =
        fixed_before(b->f, at, b->own->paragraph, b->own->at);
    if (fixed &&
        (!latest || named_before(latest->paragraph, latest->at, fixed->paragraph, fixed->at)))
    {
        return fixed->reach;
    }
    return latest ? latest->reach : INT64_MIN;
}

/* Whether the composer places the object: one with a wrap, and with a margin note among them every
 * margin note, since they stand in one pile. */
static bool composed(const frame_composition *f, size_t paragraph, const held_object *o)
{
    return (o->stand.wrap->kind != LITRYN_PUBLISHING_WRAP_NONE ||
            ((f->object_parts & LITRYN_TEXT_PART_MARGINAL) && in_margin(&o->stand))) &&
           !fixed_at(f, paragraph, o->at);
}

static size_t composed_next(void *user, size_t from)
{
    const frame_composition *f = user;
    const size_t end = f->flow.note_count ? f->note_paragraph : f->paragraphs;
    const size_t at =
        litryn_text_sequence_find_paragraph(f->context->items.chunks, from, f->object_parts);
    return at < end ? at : SIZE_MAX;
}

static bool composed_read(void *user, size_t paragraph, size_t at, litryn_paragraph_object *out)
{
    const frame_composition *f = user;
    held_object o;
    for (bool found = object_from(f, paragraph, at, &o); found;
         found = object_from(f, paragraph, o.at + 1, &o))
    {
        if (composed(f, paragraph, &o))
        {
            *out = (litryn_paragraph_object){.paragraph = paragraph,
                                             .at = o.at,
                                             .in_line = o.in_line,
                                             .edge = o.stand.anchor == LITRYN_TEXT_OBJECT_TOP ||
                                                     o.stand.anchor == LITRYN_TEXT_OBJECT_BOTTOM,
                                             .above = o.stand.anchor == LITRYN_TEXT_OBJECT_ABOVE};
            return true;
        }
        if (!o.in_line)
        {
            break;
        }
    }
    return false;
}

/* The first run a frame of page `page` can be in. */
static size_t run_of_page(const frame_composition *f, size_t page)
{
    size_t low = 0;
    size_t high = f->runs_back ? 0 : f->run_count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (f->runs[middle].page + (f->runs[middle].count - 1) < page)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

/* The block an object at `at` makes in each column of the text on its page, each appended to
 * `blocks`, ascending by region; or without it whether it makes any. */
static litryn_result text_blocks(const frame_composition *f, const litryn_text_object_place *at,
                                 const litryn_publishing_wrap *wrap, litryn_vector *blocks,
                                 bool *any)
{
    *any = false;
    for (size_t r = run_of_page(f, at->page);
         r < f->run_count && (f->runs_back || f->runs[r].page <= at->page); ++r)
    {
        const struct frame_run *run = &f->runs[r];
        if (at->page < run->page || at->page - run->page >= run->count)
        {
            continue;
        }
        const size_t nth = at->page - run->page;
        for (size_t i = 0; i < run->columns; ++i)
        {
            litryn_publishing_wrap_block block;
            bool makes;
            TRY(litryn_publishing_wrap_box(f->request->frames->publishing, at->frame, at->box, wrap,
                                           run->frame + nth, i, &block, &makes));
            if (!makes)
            {
                continue;
            }
            *any = true;
            if (!blocks)
            {
                return LITRYN_OK;
            }
            const litryn_paragraph_wrap made = {.region = run->region + nth * run->columns + i,
                                                .top = block.top,
                                                .bottom = block.bottom,
                                                .left = block.left,
                                                .right = block.right,
                                                .column = block.column};
            TRY(litryn_vector_append(blocks, &made, 1));
        }
    }
    return LITRYN_OK;
}

static litryn_result composed_place(void *user, const litryn_paragraph_object_lines *lines,
                                    const litryn_paragraph_object *before, size_t count,
                                    litryn_paragraph_object *o, bool *fits, litryn_vector *blocks)
{
    const frame_composition *f = user;
    held_object held;
    if (!object_at(f, o->paragraph, o->at, &held))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_object_lines at;
    TRY(region_line(f, lines->region, lines->top, &at.own));
    at.next = at.own;
    if (lines->next_region < f->flow.region_count)
    {
        TRY(region_line(f, lines->next_region, lines->next_top, &at.next));
    }
    at.text_end = lines->text_end == INT64_MIN ? INT64_MIN : at.own.box[1] + lines->text_end;
    composed_before placed = {.f = f, .before = before, .count = count, .own = o};
    litryn_text_object_place put;
    TRY(litryn_text_object_place_at(f->request->frames->publishing, &held.stand, &at,
                                    composed_reach, &placed, &put));
    o->page = put.page;
    o->stands_region = put.frame == at.own.frame && put.column == at.own.column
                           ? lines->region
                           : lines->next_region;
    memcpy(o->box, put.box, sizeof(o->box));
    o->left_out = put.left_out;
    o->pile = put.left_out ? 0 : (unsigned)put.pile;
    o->reach = put.reach;
    *fits = put.fits;
    bool any;
    return put.left_out || held.stand.wrap->kind == LITRYN_PUBLISHING_WRAP_NONE
               ? LITRYN_OK
               : text_blocks(f, &put, held.stand.wrap, blocks, &any);
}

void litryn_frame_place_objects(frame_composition *f, unsigned parts)
{
    f->object_parts = LITRYN_TEXT_PART_WRAPS |
                      (parts & LITRYN_TEXT_PART_MARGIN_WRAP ? LITRYN_TEXT_PART_MARGINAL : 0u);
    f->composed_objects = (litryn_paragraph_objects){
        .user = f, .next = composed_next, .read = composed_read, .place = composed_place};
    f->flow.objects = &f->composed_objects;
}

/* How far one pile comes: in a column whose box starts at (left, top), or in a margin of its page
 * (frame SIZE_MAX). `above` lines, how far one object comes, over [over[0], over[1]) across (zero
 * for the others). Ascending by page. */
typedef struct pile_mark
{
    size_t page, frame;
    unsigned pile;
    litryn_layout_unit left, top, over[2], reach;
} pile_mark;

/* The text as it is set, read where its objects stand. */
typedef struct laid_text
{
    const frame_composition *f;
    const litryn_publishing_flow_view *view;
    litryn_publishing_flow_lines places;
    litryn_paragraph_line_reader lines;
    litryn_vector piles; /* pile_mark */
} laid_text;

static pile_mark mark_of(const litryn_text_object_place *at, const litryn_text_object_line *own)
{
    const bool column = column_pile((unsigned)at->pile);
    const bool above = at->pile == LITRYN_TEXT_OBJECT_PILE_ABOVE;
    return (pile_mark){.page = at->page,
                       .frame = column ? at->frame : SIZE_MAX,
                       .pile = (unsigned)at->pile,
                       .left = column ? own->box[0] : 0,
                       .top = column ? own->box[1] : 0,
                       .over = {above ? at->box[0] : 0, above ? at->box[2] : 0},
                       .reach = at->reach};
}

static bool one_pile(const pile_mark *a, const pile_mark *b)
{
    return a->page == b->page && a->frame == b->frame && a->pile == b->pile && a->left == b->left &&
           a->top == b->top;
}

/* The mark of that pile: where it stands or would, *there whether it does. */
static size_t mark_at(const litryn_vector *piles, const pile_mark *m, bool *there)
{
    const pile_mark *all = piles->data;
    size_t low = 0;
    size_t high = piles->length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (all[middle].page < m->page)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    for (*there = false; low < piles->length && all[low].page == m->page; ++low)
    {
        if (one_pile(&all[low], m) && all[low].over[0] == m->over[0] &&
            all[low].over[1] == m->over[1])
        {
            *there = true;
            break;
        }
    }
    return low;
}

static litryn_layout_unit laid_reach(void *user, const litryn_text_object_place *at,
                                     const litryn_text_object_line *own)
{
    const laid_text *t = user;
    const pile_mark m = mark_of(at, own);
    const pile_mark *all = t->piles.data;
    if (at->pile != LITRYN_TEXT_OBJECT_PILE_ABOVE)
    {
        bool there;
        const size_t slot = mark_at(&t->piles, &m, &there);
        return there ? all[slot].reach : INT64_MIN;
    }
    litryn_layout_unit reach = INT64_MIN;
    for (size_t i = t->piles.length; i-- > 0 && all[i].page >= m.page;)
    {
        reach = one_pile(&all[i], &m) && over(all[i].over, m.over) && all[i].reach > reach
                    ? all[i].reach
                    : reach;
    }
    return reach;
}

/* The object at `at` joins its pile. */
static litryn_result pile_put(laid_text *t, const litryn_text_object_place *at,
                              const litryn_text_object_line *own)
{
    if (at->left_out || at->pile == LITRYN_TEXT_OBJECT_PILE_NONE)
    {
        return LITRYN_OK;
    }
    const pile_mark m = mark_of(at, own);
    bool there;
    const size_t slot = mark_at(&t->piles, &m, &there);
    if (!there)
    {
        TRY(litryn_vector_append(&t->piles, &m, 1));
        pile_mark *place = (pile_mark *)t->piles.data + slot;
        memmove(place + 1, place, (t->piles.length - 1 - slot) * sizeof(*place));
    }
    ((pile_mark *)t->piles.data)[slot] = m;
    return LITRYN_OK;
}

/* The line object `o` of `paragraph` stands at: its paragraph's first, or the one its byte is in;
 * SIZE_MAX for none. */
static size_t laid_line(laid_text *t, size_t paragraph, const held_object *o)
{
    const litryn_paragraph_selection p = *litryn_paragraph_selection_read(&t->lines, paragraph);
    if (!p.line_count)
    {
        return SIZE_MAX;
    }
    size_t low = p.first_line;
    size_t high = low + p.line_count - 1;
    const size_t byte =
        o->in_line
            ? litryn_text_paragraph_get(&t->f->context->items, paragraph).logical_start + o->at
            : 0;
    while (o->in_line && low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (litryn_paragraph_position_read(&t->lines, middle).consumed_boundary > byte)
        {
            high = middle;
        }
        else
        {
            low = middle + 1;
        }
    }
    return low;
}

/* Line `line` as an object's place is read from it; not held where no column has it. */
static litryn_result line_read(laid_text *t, size_t line, size_t *column,
                               litryn_text_object_line *out, bool *held)
{
    litryn_publishing_flow_line l;
    TRY(litryn_publishing_flow_line_at(&t->places, line, &l));
    *held = l.column < t->view->column_count;
    if (!*held)
    {
        return LITRYN_OK;
    }
    const litryn_publishing_column_box *box = &t->view->columns[l.column].box;
    *column = l.column;
    *out = (litryn_text_object_line){.frame = box->frame,
                                     .column = box->column,
                                     .top = l.block_start,
                                     .box = {box->left, box->top, box->right, box->bottom}};
    if (l.lane)
    {
        const litryn_layout_unit set[4] = {l.left, l.top, l.right, l.bottom};
        memcpy(out->box, set, sizeof(set));
    }
    return LITRYN_OK;
}

/* Where the object of `paragraph` at line `line` stands: false where no column holds that. */
static litryn_result laid_place(laid_text *t, size_t paragraph, const held_object *o, size_t line,
                                litryn_text_object_place *out, litryn_text_object_line *own,
                                bool *stands)
{
    litryn_text_object_lines at;
    size_t column;
    TRY(line_read(t, line, &column, &at.own, stands));
    if (!*stands)
    {
        return LITRYN_OK;
    }
    at.next = at.own;
    at.text_end = INT64_MIN;
    if (!o->in_line && !ends_text(t->f, paragraph))
    {
        const litryn_paragraph_selection next =
            *litryn_paragraph_selection_read(&t->lines, paragraph + 1);
        size_t beside;
        litryn_text_object_line first;
        bool held = false;
        TRY(next.line_count ? line_read(t, next.first_line, &beside, &first, &held) : LITRYN_OK);
        if (held)
        {
            at.next = first;
        }
    }
    for (size_t k = line; o->stand.anchor == LITRYN_TEXT_OBJECT_ABOVE && k-- > 0;)
    {
        litryn_publishing_flow_line before;
        TRY(litryn_publishing_flow_line_at(&t->places, k, &before));
        if (before.column != column)
        {
            break;
        }
        if (before.block_end > before.block_start)
        {
            at.text_end = before.block_end;
            break;
        }
    }
    *own = at.own;
    return litryn_text_object_place_at(t->f->request->frames->publishing, &o->stand, &at,
                                       laid_reach, t, out);
}

/* The object at a line of the text, as the composer placed it or the graph gives it. */
static litryn_result given_place(const laid_text *t, const litryn_paragraph_object *made,
                                 const litryn_publishing_anchor_wrap *fixed,
                                 litryn_text_object_place *out, litryn_text_object_line *own)
{
    if (fixed)
    {
        litryn_publishing_column_box box;
        TRY(litryn_publishing_column_materialize(t->f->request->frames->publishing, fixed->frame,
                                                 fixed->column, &box));
        *own = (litryn_text_object_line){.frame = box.frame,
                                         .column = box.column,
                                         .box = {box.left, box.top, box.right, box.bottom}};
        *out = (litryn_text_object_place){.page = fixed->page,
                                          .pile = (litryn_text_object_pile)fixed->pile,
                                          .reach = fixed->reach};
        memcpy(out->box, fixed->box, sizeof(out->box));
    }
    else
    {
        TRY(region_line(t->f, made->stands_region, 0, own));
        *out = (litryn_text_object_place){.page = made->page,
                                          .pile = (litryn_text_object_pile)made->pile,
                                          .reach = made->reach,
                                          .left_out = made->left_out};
        memcpy(out->box, made->box, sizeof(out->box));
    }
    out->frame = own->frame;
    out->column = own->column;
    return LITRYN_OK;
}

/* Object `o` of paragraph `i` where it stands, `placed` the composer's record of it (NULL: none),
 * into `out` where given; *reached the first the text was not set around though it reaches it. */
static litryn_result laid_object(laid_text *t, size_t i, const held_object *o,
                                 const litryn_paragraph_object *placed, litryn_vector *out,
                                 litryn_frame_reached *reached)
{
    const frame_composition *f = t->f;
    const bool note = f->flow.note_count && i >= f->note_paragraph;
    const litryn_publishing_anchor_wrap *fixed = fixed_at(f, i, o->at);
    const size_t line = laid_line(t, i, o);
    litryn_text_object_place at;
    litryn_text_object_line own;
    bool stands = true;
    /* Where the lines moved once they were placed, one no line goes around stands by its own. */
    if (fixed || (placed && (placed->blocks || !t->view->realigned)))
    {
        TRY(given_place(t, placed, fixed, &at, &own));
    }
    else
    {
        stands = line != SIZE_MAX;
        TRY(stands ? laid_place(t, i, o, line, &at, &own, &stands) : LITRYN_OK);
    }
    if (!stands)
    {
        return LITRYN_OK; /* Its line is on no page. */
    }
    TRY(pile_put(t, &at, &own));
    const bool wraps = !at.left_out && o->stand.wrap->kind != LITRYN_PUBLISHING_WRAP_NONE;
    if (wraps && !fixed && f->runs &&
        (note ? reached->note == SIZE_MAX : f->object_refusal && !reached->refused))
    {
        bool any;
        TRY(text_blocks(f, &at, o->stand.wrap, NULL, &any));
        reached->note = note && any ? i : reached->note;
        reached->refused |= !note && any;
    }
    if (!out)
    {
        return LITRYN_OK;
    }
    litryn_text_layout_object laid = {.paragraph = i,
                                      .at = o->at,
                                      .line = line,
                                      .page = at.page,
                                      .frame = at.frame,
                                      .column = at.column,
                                      .box = {at.box[0], at.box[1], at.box[2], at.box[3]},
                                      .left_out = at.left_out,
                                      .fixed = fixed != NULL,
                                      .pile = at.left_out ? 0 : (unsigned)at.pile,
                                      .reach = at.reach,
                                      .group = placed ? placed->group : 0,
                                      .floor = placed ? placed->floor : 0};
    if (wraps && !note)
    {
        laid.wrap = litryn_text_wrap_moved(*o->stand.wrap,
                                           (litryn_text_moved){.entry = o->origin.source_entry,
                                                               .by = (litryn_i64)o->origin.start});
    }
    return litryn_vector_append(out, &laid, 1);
}

static litryn_result laid_objects(laid_text *t, const litryn_paragraph_optimizer_view *selected,
                                  litryn_vector *out, litryn_frame_reached *reached)
{
    const frame_composition *f = t->f;
    const litryn_text_sequence *chunks = f->context->items.chunks;
    size_t next = 0;
    for (size_t i = litryn_text_sequence_find_paragraph(chunks, 0, LITRYN_TEXT_PART_APART);
         i < f->paragraphs;
         i = litryn_text_sequence_find_paragraph(chunks, i + 1, LITRYN_TEXT_PART_APART))
    {
        held_object o;
        for (bool found = object_from(f, i, 0, &o); found;
             found = o.in_line && object_from(f, i, o.at + 1, &o))
        {
            const litryn_paragraph_object *made =
                next < selected->object_count ? &selected->objects[next] : NULL;
            const bool placed = made && made->paragraph == i && made->at == o.at;
            next += placed;
            TRY(laid_object(t, i, &o, placed ? made : NULL, out, reached));
        }
    }
    return next == selected->object_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_frame_laid_objects(const frame_composition *f,
                                        const litryn_paragraph_optimizer_view *selected,
                                        const litryn_publishing_flow_result *flow,
                                        litryn_vector *out, litryn_frame_reached *reached)
{
    *reached = (litryn_frame_reached){.note = SIZE_MAX};
    if (!(litryn_text_sequence_flags(f->context->items.chunks) & LITRYN_TEXT_PART_APART))
    {
        return LITRYN_OK;
    }
    litryn_publishing_flow_view view;
    laid_text t = {.f = f, .view = &view, .lines = {.result = selected->result}};
    TRY(litryn_publishing_flow_get(flow, &view));
    TRY(litryn_publishing_flow_read(flow, &t.places));
    TRY(litryn_vector_init(&t.piles, f->allocator, sizeof(pile_mark), _Alignof(pile_mark)));
    const litryn_result r = laid_objects(&t, selected, out, reached);
    litryn_vector_destroy(&t.piles);
    return r;
}
