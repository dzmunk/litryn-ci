#include "paragraph_objects_internal.h"
#include <string.h>

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* The text's own objects with a wrap in a local edit's walk (litryn_optimizer_walk;
 * PARAGRAPH_OPTIMIZATION "Objects with a wrap"). An object's place follows from the text up to its
 * keep group, set around those that stand before it, and from the piles of the objects before it.
 * Between two stops of the walk, once the text stands as it stood, the last generation's keep their
 * places together: no text of one that a stop holds is set around them (litryn_objects_walk_start),
 * and while they make no text placed before them set again, the same blocks stand ahead, and the
 * piles they join are the same. Within a stop each is placed anew. */

/* A block's region and its top there; the region SIZE_MAX for none. */
typedef struct block_place
{
    size_t region;
    litryn_layout_unit top;
} block_place;

static block_place sooner(block_place x, block_place y)
{
    return y.region < x.region || (y.region == x.region && y.top < x.top) ? y : x;
}

/* What an object comes to with others. */
typedef struct objects_fold
{
    size_t back; /* It and all after it: the first paragraph set again around one of them. */
    /* It and those after it up to the next stop: the first page one stands on; the first region
     * that has the line of one placed over its line (SIZE_MAX: none has); their first block, and
     * the first of those at their column's top or foot. */
    size_t page, above;
    block_place first, edge;
    bool other;     /* Its own: the lines it was placed by place it elsewhere now. */
    size_t reaches; /* It and all before it: one past the last region a block of theirs is in. */
} objects_fold;

/* The flow's objects in the order written, read ahead by one. */
typedef struct object_names
{
    const litryn_paragraph_objects *flow; /* NULL: none. */
    size_t paragraph, from;               /* Where to read on: from that byte of the paragraph. */
    litryn_paragraph_object at;           /* Its paragraph SIZE_MAX past the last. */
} object_names;

static void name_next(object_names *n)
{
    n->at = (litryn_paragraph_object){0};
    while (n->paragraph != SIZE_MAX)
    {
        if (n->flow->read(n->flow->user, n->paragraph, n->from, &n->at))
        {
            n->from = n->at.at + 1;
            return;
        }
        n->paragraph = n->flow->next(n->flow->user, n->paragraph + 1);
        n->from = 0;
    }
    n->at.paragraph = SIZE_MAX;
}

static object_names names_begin(const litryn_paragraph_objects *flow)
{
    object_names n = {.flow = flow, .paragraph = flow ? flow->next(flow->user, 0) : SIZE_MAX};
    name_next(&n);
    return n;
}

/* Whether the last generation's byte `at` of paragraph `i` stood past every region. */
static bool stood_past(const litryn_plan_generation *was, size_t i, size_t at)
{
    litryn_paragraph_start_reader starts = {0};
    litryn_driver_reader plans = {0};
    const size_t start = litryn_paragraph_start_read(&starts, was->begins, was->plans, i)->region;
    const reuse_plan *e = litryn_driver_record_at(was->plans, &plans, i);
    size_t region = start;
    for (size_t k = 0; e && k < plan_lines(e); ++k)
    {
        const litryn_paragraph_optimizer_line *l = &plan_line(e, k)->value;
        region = start + l->flow.region;
        if (l->selected.consumed_boundary > at)
        {
            break;
        }
    }
    return region >= was->regions.count;
}

/* Whether the last generation moved its paragraph `i` with its keep group on past every region. */
static bool moved_past(const litryn_plan_generation *was, size_t i)
{
    litryn_paragraph_start_reader starts = {0};
    litryn_driver_reader plans = {0};
    const reuse_plan *first = litryn_driver_record_at(was->plans, &plans, i);
    while (i)
    {
        const reuse_plan *before = litryn_driver_record_at(was->plans, &plans, i - 1);
        if (!before || !before->next)
        {
            break;
        }
        first = before;
        --i;
    }
    return first && first->floor >= was->regions.count &&
           litryn_paragraph_start_read(&starts, was->begins, was->plans, i)->region <
               was->regions.count;
}

/* Reads the flow's names on to (paragraph, at). *alike false at one the last generation has no
 * object for, though its text is not an edit's and stood on a page. One over its line that found
 * no room in any region may find some now: its properties are the flow's to change. */
static litryn_result names_to(litryn_objects_walk *w, const litryn_optimizer_builder *b,
                              object_names *n, size_t paragraph, size_t at, bool *alike)
{
    const litryn_plan_generation *last = store_generation(b->request);
    while (*alike && litryn_object_before(n->at.paragraph, n->at.at, paragraph, at))
    {
        const size_t was = litryn_edit_index_last(&b->edits, n->at.paragraph, NULL);
        *alike = was == SIZE_MAX || stood_past(last, was, n->at.at);
        if (*alike && was != SIZE_MAX && n->at.above && moved_past(last, was))
        {
            TRY(litryn_vector_append(&w->tried, &n->at.paragraph, 1));
        }
        name_next(n);
    }
    return LITRYN_OK;
}

static bool same_block(const litryn_paragraph_wrap *x, const litryn_paragraph_wrap *y)
{
    return x->region == y->region && x->top == y->top && x->bottom == y->bottom &&
           x->left == y->left && x->right == y->right && x->column == y->column;
}

/* The first of the blocks, ascending by region, in `region` or past it. */
static size_t blocks_from(const litryn_vector *blocks, size_t region)
{
    const litryn_paragraph_wrap *all = blocks->data;
    size_t low = 0;
    size_t high = blocks->length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (all[middle].region < region)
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

/* Whether the last generation's object `i` made the block. */
static bool block_stood(const litryn_plan_generation *was, size_t i, const litryn_paragraph_wrap *w)
{
    const litryn_paragraph_object *o = (const litryn_paragraph_object *)was->objects.data + i;
    const litryn_paragraph_wrap *blocks = was->blocks.data;
    const litryn_block_owner *owners = was->owners.data;
    for (size_t k = blocks_from(&was->blocks, w->region);
         k < was->blocks.length && blocks[k].region == w->region; ++k)
    {
        if (owners[k].paragraph == o->paragraph && owners[k].at == o->at)
        {
            return same_block(&blocks[k], w);
        }
    }
    return false;
}

static bool same_place(const litryn_paragraph_object *x, const litryn_paragraph_object *y)
{
    return x->page == y->page && x->stands_region == y->stands_region &&
           x->left_out == y->left_out && x->pile == y->pile && x->reach == y->reach &&
           !memcmp(x->box, y->box, sizeof(x->box)) && x->blocks == y->blocks;
}

/* Whether the lines object `i` was placed by, and the objects before it, place it where it stood:
 * its page's geometry and its own properties are read again. */
static litryn_result places_alike(const litryn_objects_walk *w, litryn_optimizer_builder *b,
                                  size_t i, bool *alike)
{
    const litryn_paragraph_objects *flow = b->objects.flow->objects;
    const litryn_paragraph_object *o = (const litryn_paragraph_object *)w->objects.data + i;
    litryn_vector *blocks = &b->objects.blocks;
    *alike = o->lines.region < b->objects.flow->region_count;
    if (!*alike)
    {
        return LITRYN_OK;
    }
    litryn_paragraph_object now = {.paragraph = o->paragraph,
                                   .at = o->at,
                                   .in_line = o->in_line,
                                   .edge = o->edge,
                                   .above = o->above,
                                   .region = o->lines.region};
    bool fits = true;
    litryn_vector_clear(blocks);
    TRY(flow->place(flow->user, &o->lines, w->objects.data, i, &now, &fits, blocks));
    now.blocks = blocks->length;
    *alike = same_place(o, &now);
    for (size_t k = 0; *alike && k < blocks->length; ++k)
    {
        *alike = block_stood(store_generation(b->request), i,
                             (const litryn_paragraph_wrap *)blocks->data + k);
    }
    return LITRYN_OK;
}

/* Each object's blocks, and the text set again around the ones after it. */
static void blocks_fold(litryn_objects_walk *w, const litryn_plan_generation *was)
{
    const litryn_paragraph_object *all = w->objects.data;
    objects_fold *folds = w->folds.data;
    const litryn_paragraph_wrap *blocks = was->blocks.data;
    const litryn_block_owner *owners = was->owners.data;
    for (size_t k = was->blocks.length; k-- > 0;)
    {
        const litryn_paragraph_wrap *at = &blocks[k];
        objects_fold *own =
            &folds[litryn_optimizer_object_slot(&was->objects, owners[k].paragraph, owners[k].at)];
        own->first = sooner(own->first, (block_place){at->region, at->top});
        own->reaches = at->region >= own->reaches ? at->region + 1 : own->reaches;
    }
    size_t back = SIZE_MAX;
    for (size_t i = w->objects.length; i-- > 0;)
    {
        back = all[i].back < back ? all[i].back : back;
        folds[i].back = back;
    }
    for (size_t i = 1; i < w->objects.length; ++i)
    {
        folds[i].reaches =
            folds[i - 1].reaches > folds[i].reaches ? folds[i - 1].reaches : folds[i].reaches;
    }
}

void litryn_objects_walk_fold(litryn_objects_walk *w, const litryn_walk_stop *stops, size_t count)
{
    const litryn_paragraph_object *all = w->objects.data;
    objects_fold *folds = w->folds.data;
    for (size_t i = w->objects.length; i-- > 0;)
    {
        objects_fold *own = &folds[i];
        own->page = all[i].page;
        own->above = all[i].above ? all[i].lines.region : SIZE_MAX;
        own->edge = all[i].edge ? own->first : (block_place){.region = SIZE_MAX};
        bool joined = i + 1 < w->objects.length;
        for (; count && stops[count - 1].first > all[i].paragraph; --count)
        {
            joined = false;
        }
        if (!joined)
        {
            continue;
        }
        const objects_fold *after = &folds[i + 1];
        own->page = after->page < own->page ? after->page : own->page;
        own->above = after->above < own->above ? after->above : own->above;
        own->first = sooner(own->first, after->first);
        own->edge = sooner(own->edge, after->edge);
    }
}

litryn_result litryn_objects_walk_begin(litryn_objects_walk *w, litryn_optimizer_builder *b,
                                        bool *alike)
{
    const litryn_plan_generation *was = store_generation(b->request);
    const size_t count = was->objects.length;
    *alike = true;
    if (!count && !b->objects.flow)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_init(&w->objects, b->result->allocator, sizeof(litryn_paragraph_object),
                           _Alignof(litryn_paragraph_object)));
    TRY(litryn_vector_init(&w->folds, b->result->allocator, sizeof(objects_fold),
                           _Alignof(objects_fold)));
    TRY(litryn_vector_init(&w->tried, b->result->allocator, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_append(&w->objects, was->objects.data, count));
    TRY(litryn_vector_reserve_exact(&w->folds, count));
    litryn_paragraph_object *all = w->objects.data;
    object_names names = names_begin(b->objects.flow ? b->objects.flow->objects : NULL);
    for (size_t i = 0; *alike && i < count; ++i)
    {
        litryn_paragraph_object *o = &all[i];
        objects_fold own = {.first = {.region = SIZE_MAX}};
        size_t at;
        const bool edited =
            litryn_edit_index_side(&b->edits, o->paragraph, &at) == LITRYN_EDIT_INSIDE;
        o->paragraph = litryn_edit_index_place(&b->edits, o->paragraph);
        o->group = litryn_edit_index_place(&b->edits, o->group);
        o->back = litryn_edit_index_place(&b->edits, o->back);
        if (!edited)
        {
            TRY(names_to(w, b, &names, o->paragraph, o->at, alike));
            const litryn_paragraph_object *now = &names.at;
            *alike = *alike && b->objects.flow && now->paragraph == o->paragraph &&
                     now->at == o->at && now->in_line == o->in_line && now->edge == o->edge &&
                     now->above == o->above;
            if (!*alike)
            {
                return LITRYN_OK;
            }
            name_next(&names);
            bool same;
            TRY(places_alike(w, b, i, &same));
            own.other = !same;
        }
        TRY(litryn_vector_append(&w->folds, &own, 1));
    }
    TRY(names_to(w, b, &names, SIZE_MAX, 0, alike));
    if (*alike)
    {
        blocks_fold(w, was);
    }
    return LITRYN_OK;
}

void litryn_objects_walk_end(litryn_objects_walk *w)
{
    litryn_vector_destroy(&w->objects);
    litryn_vector_destroy(&w->folds);
    litryn_vector_destroy(&w->tried);
}

size_t litryn_objects_walk_start(const litryn_objects_walk *w, size_t start)
{
    /* Their groups ascend with their names. */
    const litryn_paragraph_object *all = w->objects.data;
    size_t low = 0;
    size_t high = w->folds.length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (all[middle].group < start)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    const size_t back =
        low < w->folds.length ? ((const objects_fold *)w->folds.data)[low].back : start;
    return back < start ? back : start;
}

litryn_result litryn_objects_walk_stops(const litryn_objects_walk *w,
                                        const litryn_optimizer_builder *b, size_t rooms,
                                        litryn_vector *stops)
{
    const litryn_paragraph_object *all = w->objects.data;
    const objects_fold *folds = w->folds.data;
    for (size_t i = 0; i < w->folds.length; ++i)
    {
        if (folds[i].other ||
            (all[i].paragraph < rooms && all[i].asked.region >= b->reuse_rooms.first))
        {
            const litryn_walk_stop stop = {all[i].back, all[i].paragraph + 1};
            TRY(litryn_vector_append(stops, &stop, 1));
        }
    }
    const size_t *tried = w->tried.data;
    for (size_t i = 0; i < w->tried.length; ++i)
    {
        const litryn_walk_stop stop = {tried[i], tried[i] + 1};
        TRY(litryn_vector_append(stops, &stop, 1));
    }
    return LITRYN_OK;
}

/* Whether the block (x, its owner) stands after the other among the flow's. */
static bool block_after(const litryn_paragraph_wrap *x, const litryn_block_owner *x_owner,
                        const litryn_paragraph_wrap *y, const litryn_block_owner *y_owner)
{
    return x->region != y->region ? x->region > y->region
                                  : x_owner->kind != LITRYN_BLOCK_GIVEN &&
                                        litryn_object_before(y_owner->paragraph, y_owner->at,
                                                             x_owner->paragraph, x_owner->at);
}

/* The last generation's objects [from, to) join the result's, which come before them, with their
 * blocks. */
static litryn_result take_over(const litryn_objects_walk *w, litryn_optimizer_builder *b,
                               size_t from, size_t to)
{
    if (from == to)
    {
        return LITRYN_OK;
    }
    const litryn_plan_generation *was = store_generation(b->request);
    const litryn_paragraph_object *olds = was->objects.data;
    litryn_vector *objects = &b->result->objects;
    const size_t before = objects->length;
    TRY(litryn_vector_append(objects, (const litryn_paragraph_object *)w->objects.data + from,
                             to - from));
    litryn_paragraph_object *all = objects->data;
    size_t more = 0;
    for (size_t i = before; i < objects->length; ++i)
    {
        const size_t last = i ? all[i - 1].last_page : 0;
        all[i].last_page = last > all[i].page ? last : all[i].page;
        more += all[i].blocks;
    }
    litryn_vector *wraps = &b->result->wraps;
    litryn_vector *owners = &b->objects.owners;
    TRY(litryn_vector_reserve(wraps, wraps->length + more));
    TRY(litryn_vector_reserve(owners, owners->length + more));
    litryn_paragraph_wrap *made = wraps->data;
    litryn_block_owner *whose = owners->data;
    const litryn_paragraph_wrap *blocks = was->blocks.data;
    const litryn_block_owner *had = was->owners.data;
    size_t left = wraps->length;
    size_t at = left + more;
    wraps->length = owners->length = at;
    /* From the last on, so that each moves once. */
    const size_t reaches = ((const objects_fold *)w->folds.data)[to - 1].reaches;
    for (size_t k = blocks_from(&was->blocks, reaches); more && k-- > 0;)
    {
        litryn_block_owner owner = had[k];
        if (litryn_object_before(owner.paragraph, owner.at, olds[from].paragraph, olds[from].at) ||
            (to < was->objects.length &&
             !litryn_object_before(owner.paragraph, owner.at, olds[to].paragraph, olds[to].at)))
        {
            continue;
        }
        owner.paragraph = litryn_edit_index_place(&b->edits, owner.paragraph);
        while (left && block_after(&made[left - 1], &whose[left - 1], &blocks[k], &owner))
        {
            --left;
            --at;
            made[at] = made[left];
            whose[at] = whose[left];
        }
        --at;
        made[at] = blocks[k];
        whose[at] = owner;
        b->objects.end = blocks[k].region >= b->objects.end ? blocks[k].region + 1 : b->objects.end;
        --more;
    }
    if (more)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_optimizer_objects_blocks(b);
    return LITRYN_OK;
}

litryn_result litryn_objects_walk_hold(const litryn_objects_walk *w, litryn_optimizer_builder *b,
                                       size_t now, size_t to)
{
    if (!b->objects.flow)
    {
        return LITRYN_OK;
    }
    const size_t before = b->result->objects.length;
    TRY(take_over(w, b, litryn_optimizer_object_slot(&w->objects, now, 0),
                  litryn_optimizer_object_slot(&w->objects, to, 0)));
    /* The text placed now is before theirs too, and may have asked for more. */
    const litryn_vector *groups = &b->objects.groups;
    const litryn_object_mark *asked =
        groups->length ? (const litryn_object_mark *)groups->data + groups->length - 1 : NULL;
    litryn_paragraph_object *all = b->result->objects.data;
    for (size_t i = before; asked && i < b->result->objects.length; ++i)
    {
        all[i].asked = litryn_optimizer_deeper(asked->asked, all[i].asked);
    }
    if (to == b->text.paragraph_count)
    {
        return LITRYN_OK; /* No object is placed after them. */
    }
    litryn_object_mark m = {.from = {.paragraph = now,
                                     .line = b->result->line_count,
                                     .selected = litryn_optimizer_fast_selected(b),
                                     .cursor = b->cursor,
                                     .held_region = b->result->held_region},
                            .asked = litryn_optimizer_held_asked(b, now, to),
                            .held = to - now};
    return litryn_optimizer_mark_put(b, &m);
}

litryn_result litryn_objects_walk_moved(litryn_optimizer_builder *b,
                                        const litryn_optimizer_group *from,
                                        const litryn_optimizer_cursor *end)
{
    if (!b->objects.flow)
    {
        return LITRYN_OK;
    }
    /* Set free, they asked their region for their own places alone. */
    litryn_object_mark m = {.from = *from, .asked = {end->region, end->used}};
    return litryn_optimizer_mark_put(b, &m);
}

/* The next of the last generation's blocks from `k` on, in a region before `end`, that is of an
 * object before the `later`th and stands ahead of the cursor; their count for none. */
static size_t ahead_was(const litryn_optimizer_builder *b, size_t k, size_t later, size_t end)
{
    const litryn_plan_generation *was = store_generation(b->request);
    const litryn_optimizer_cursor *at = &b->cursor;
    const litryn_paragraph_wrap *blocks = was->blocks.data;
    const litryn_block_owner *owners = was->owners.data;
    const litryn_paragraph_object *stop =
        later < was->objects.length ? (const litryn_paragraph_object *)was->objects.data + later
                                    : NULL;
    for (; k < was->blocks.length && blocks[k].region < end; ++k)
    {
        if ((blocks[k].region > at->region || !at->used || blocks[k].bottom > at->used) &&
            (!stop ||
             litryn_object_before(owners[k].paragraph, owners[k].at, stop->paragraph, stop->at)))
        {
            return k;
        }
    }
    return was->blocks.length;
}

/* The same of the result's objects' own. */
static size_t ahead_now(const litryn_optimizer_builder *b, size_t k, size_t end)
{
    const litryn_optimizer_cursor *at = &b->cursor;
    const litryn_paragraph_wrap *blocks = b->result->wraps.data;
    const litryn_block_owner *owners = b->objects.owners.data;
    for (; k < b->result->wraps.length && blocks[k].region < end; ++k)
    {
        if (owners[k].kind != LITRYN_BLOCK_GIVEN &&
            (blocks[k].region > at->region || !at->used || blocks[k].bottom > at->used))
        {
            return k;
        }
    }
    return b->result->wraps.length;
}

/* Whether the text from the cursor on meets the same blocks of the objects before it, the last
 * generation's first `later`. */
static bool blocks_stand(const litryn_objects_walk *w, const litryn_optimizer_builder *b,
                         size_t later)
{
    const litryn_vector *was = &store_generation(b->request)->blocks;
    const litryn_vector *now = &b->result->wraps;
    const size_t reached = later ? ((const objects_fold *)w->folds.data)[later - 1].reaches : 0;
    const size_t end = reached > b->objects.end ? reached : b->objects.end;
    if (end <= b->cursor.region)
    {
        return true;
    }
    size_t x = ahead_was(b, blocks_from(was, b->cursor.region), later, end);
    size_t y = ahead_now(b, blocks_from(now, b->cursor.region), end);
    while (x < was->length && y < now->length &&
           same_block((const litryn_paragraph_wrap *)was->data + x,
                      (const litryn_paragraph_wrap *)now->data + y))
    {
        x = ahead_was(b, x + 1, later, end);
        y = ahead_now(b, y + 1, end);
    }
    return x == was->length && y == now->length;
}

/* The last of the first `count` objects that stands in a pile on `page` or past it; `count` past
 * the last such. */
static size_t piled(const litryn_paragraph_object *all, size_t count, size_t page)
{
    for (size_t i = count; i-- > 0 && all[i].last_page >= page;)
    {
        if (all[i].pile && all[i].page >= page)
        {
            return i;
        }
    }
    return count;
}

/* Whether the objects before the last generation's `later`th, and those before the text to come
 * now, stand in the same piles on `page` and past it, in the same order. */
static bool piles_stand(const litryn_objects_walk *w, const litryn_optimizer_builder *b,
                        size_t later, size_t page)
{
    const litryn_paragraph_object *was = w->objects.data;
    const litryn_paragraph_object *now = b->result->objects.data;
    size_t x = later;
    size_t y = b->result->objects.length;
    for (;;)
    {
        const size_t i = piled(was, x, page);
        const size_t k = piled(now, y, page);
        if (i == x || k == y)
        {
            return i == x && k == y;
        }
        /* Among those of one edit any name goes. */
        size_t left = 0;
        size_t made = 0;
        const bool edited =
            litryn_edit_index_last(&b->edits, was[i].paragraph, &left) == SIZE_MAX &&
            litryn_edit_index_last(&b->edits, now[k].paragraph, &made) == SIZE_MAX && left == made;
        if (was[i].page != now[k].page || was[i].region != now[k].region ||
            was[i].pile != now[k].pile || was[i].reach != now[k].reach ||
            was[i].box[0] != now[k].box[0] || was[i].box[2] != now[k].box[2] ||
            (!edited && (was[i].paragraph != now[k].paragraph || was[i].at != now[k].at)))
        {
            return false;
        }
        x = i;
        y = k;
    }
}

bool litryn_objects_walk_stand(const litryn_objects_walk *w, const litryn_optimizer_builder *b,
                               size_t now, size_t to)
{
    if (!b->objects.flow && !w->objects.length)
    {
        return true;
    }
    const litryn_vector *placed = &b->result->objects;
    const litryn_vector *groups = &b->objects.groups;
    if (placed->length &&
        ((const litryn_paragraph_object *)placed->data)[placed->length - 1].paragraph >= now)
    {
        return false;
    }
    const size_t later = litryn_optimizer_object_slot(&w->objects, now, 0);
    if (!blocks_stand(w, b, later))
    {
        return false;
    }
    const size_t end = litryn_optimizer_object_slot(&w->objects, to, 0);
    if (later == end)
    {
        return true;
    }
    const objects_fold *left = (const objects_fold *)w->folds.data + later;
    const litryn_object_mark *asked =
        groups->length ? (const litryn_object_mark *)groups->data + groups->length - 1 : NULL;
    if (left->back < now ||
        (asked && litryn_optimizer_asked(asked->asked, left->first.region, left->first.top)) ||
        litryn_optimizer_asked(b->objects.placed, left->edge.region, left->edge.top) ||
        !piles_stand(w, b, later, left->page))
    {
        return false;
    }
    /* One over its line stands under the last line before it, which may be one placed now. */
    const litryn_paragraph_object *all = w->objects.data;
    const size_t region = b->cursor.region;
    for (size_t i = later; i < end && left[i - later].above <= region; ++i)
    {
        if (all[i].above && all[i].lines.region == region &&
            (all[i].lines.text_end == INT64_MIN || all[i].lines.text_end <= b->cursor.used) &&
            all[i].lines.text_end != litryn_optimizer_text_end(b, b->result->line_count, region))
        {
            return false;
        }
    }
    return true;
}

/* Whether an object comes out as one placed in a text set from nothing, but that the text set again
 * around it may start earlier, and the text before it have asked for more. Its last_page is a bound
 * of its own. */
static bool same_object(const litryn_paragraph_object *x, const litryn_paragraph_object *cold)
{
    const litryn_paragraph_object_lines *l = &x->lines;
    const litryn_paragraph_object_lines *m = &cold->lines;
    return x->paragraph == cold->paragraph && x->at == cold->at && x->in_line == cold->in_line &&
           x->edge == cold->edge && x->above == cold->above && x->region == cold->region &&
           same_place(x, cold) && x->group == cold->group && x->floor == cold->floor &&
           x->back <= cold->back &&
           !litryn_optimizer_asked(cold->asked, x->asked.region, x->asked.end) &&
           l->region == m->region && l->next_region == m->next_region && l->top == m->top &&
           l->next_top == m->next_top && l->text_end == m->text_end;
}

bool litryn_objects_walk_equal(const litryn_optimizer_builder *b,
                               const litryn_plan_generation *cold)
{
    const litryn_paragraph_object *x = b->result->objects.data;
    const litryn_paragraph_object *y = cold->objects.data;
    bool same = b->result->objects.length == cold->objects.length;
    size_t page = 0; /* The last one that one up to here stands on. */
    for (size_t i = 0; same && i < cold->objects.length; ++i)
    {
        page = x[i].page > page ? x[i].page : page;
        same = same_object(&x[i], &y[i]) && x[i].last_page >= page;
    }
    const litryn_paragraph_wrap *blocks = b->result->wraps.data;
    const litryn_block_owner *owners = b->objects.owners.data;
    const litryn_paragraph_wrap *made = cold->blocks.data;
    const litryn_block_owner *whose = cold->owners.data;
    size_t own = 0;
    for (size_t i = 0; same && i < b->result->wraps.length; ++i)
    {
        if (owners[i].kind == LITRYN_BLOCK_GIVEN)
        {
            continue;
        }
        same = own < cold->blocks.length && same_block(&blocks[i], &made[own]) &&
               owners[i].kind == whose[own].kind && owners[i].paragraph == whose[own].paragraph &&
               owners[i].at == whose[own].at;
        ++own;
    }
    return same && own == cold->blocks.length;
}
