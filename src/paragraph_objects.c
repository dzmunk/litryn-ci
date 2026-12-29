#include "paragraph_objects_internal.h"
#include <string.h>

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* The text's own objects with a wrap (litryn_paragraph_flow.objects; PARAGRAPH_OPTIMIZATION
 * "Objects with a wrap"). The text is set in order, and once a keep group is placed, so is each of
 * its objects, where its line stands. Its blocks join the flow's, and from the first group they
 * reach the text is set again around it; it keeps that place, wherever its line goes then. One at
 * its column's top or foot stands before the others: those whose lines are set again for it, or
 * that were placed by text it reaches, are taken out and placed again. So the text and its objects
 * come out as they would set anew around each object in turn, whatever is kept between. */

litryn_result litryn_optimizer_objects_begin(litryn_optimizer_builder *b,
                                             litryn_paragraph_flow *flow)
{
    litryn_optimizer_objects *o = &b->objects;
    litryn_paragraph_optimizer_result *r = b->result;
    TRY(litryn_vector_init(&r->objects, r->allocator, sizeof(litryn_paragraph_object),
                           _Alignof(litryn_paragraph_object)));
    TRY(litryn_vector_init(&r->wraps, r->allocator, sizeof(litryn_paragraph_wrap),
                           _Alignof(litryn_paragraph_wrap)));
    TRY(litryn_vector_init(&o->blocks, r->allocator, sizeof(litryn_paragraph_wrap),
                           _Alignof(litryn_paragraph_wrap)));
    TRY(litryn_vector_init(&o->owners, r->allocator, sizeof(litryn_block_owner),
                           _Alignof(litryn_block_owner)));
    TRY(litryn_vector_init(&o->groups, r->allocator, sizeof(litryn_object_mark),
                           _Alignof(litryn_object_mark)));
    TRY(flow->wrap_count ? litryn_vector_append(&r->wraps, flow->wraps, flow->wrap_count)
                         : LITRYN_OK);
    TRY(litryn_vector_reserve(&o->owners, flow->wrap_count));
    const litryn_block_owner given = {.kind = LITRYN_BLOCK_GIVEN};
    for (size_t i = 0; i < flow->wrap_count; ++i)
    {
        TRY(litryn_vector_append(&o->owners, &given, 1));
    }
    o->flow = flow;
    o->placed = (litryn_paragraph_depth){.end = INT64_MIN};
    return LITRYN_OK;
}

void litryn_optimizer_objects_end(litryn_optimizer_builder *b)
{
    litryn_vector_destroy(&b->objects.owners);
    litryn_vector_destroy(&b->objects.groups);
    litryn_vector_destroy(&b->objects.blocks);
}

void litryn_optimizer_objects_blocks(litryn_optimizer_builder *b)
{
    const litryn_vector *wraps = &b->result->wraps;
    b->objects.flow->wraps = wraps->data;
    b->objects.flow->wrap_count = wraps->length;
    b->alike = b->shut = (litryn_optimizer_rooms){0};
}

size_t litryn_optimizer_object_slot(const litryn_vector *objects, size_t paragraph, size_t at)
{
    const litryn_paragraph_object *all = objects->data;
    size_t low = 0;
    size_t high = objects->length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (litryn_object_before(all[middle].paragraph, all[middle].at, paragraph, at))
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

/* An element of `v`, not one of its own, put at `at`. */
static litryn_result put(litryn_vector *v, size_t at, const void *element)
{
    TRY(litryn_vector_append(v, element, 1));
    unsigned char *place = (unsigned char *)v->data + at * v->element_size;
    memmove(place + v->element_size, place, (v->length - 1 - at) * v->element_size);
    memcpy(place, element, v->element_size);
    return LITRYN_OK;
}

/* *o put among the result's at `slot`, its place. */
static litryn_result object_put(litryn_vector *objects, size_t slot, litryn_paragraph_object *o)
{
    const litryn_paragraph_object *before =
        slot ? (const litryn_paragraph_object *)objects->data + slot - 1 : NULL;
    o->last_page = before && before->last_page > o->page ? before->last_page : o->page;
    TRY(put(objects, slot, o));
    litryn_paragraph_object *all = objects->data;
    for (size_t i = slot + 1; i < objects->length && all[i].last_page < o->last_page; ++i)
    {
        all[i].last_page = o->last_page;
    }
    return LITRYN_OK;
}

static litryn_result block_put(litryn_optimizer_builder *b, const litryn_paragraph_wrap *w,
                               const litryn_block_owner *owner)
{
    const litryn_paragraph_flow *f = b->objects.flow;
    if (w->region >= f->region_count || w->top >= w->bottom || w->left < 0 || w->left >= w->right ||
        w->right > litryn_paragraph_flow_region(f, w->region).measure)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_paragraph_wrap *all = b->result->wraps.data;
    const litryn_block_owner *owners = b->objects.owners.data;
    size_t low = 0;
    size_t high = b->result->wraps.length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        const litryn_block_owner *is = &owners[middle];
        if (all[middle].region != w->region
                ? all[middle].region < w->region
                : is->kind == LITRYN_BLOCK_GIVEN ||
                      litryn_object_before(is->paragraph, is->at, owner->paragraph, owner->at))
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    b->objects.end = w->region >= b->objects.end ? w->region + 1 : b->objects.end;
    TRY(put(&b->result->wraps, low, w));
    return put(&b->objects.owners, low, owner);
}

litryn_result litryn_optimizer_mark_put(litryn_optimizer_builder *b, litryn_object_mark *m)
{
    litryn_vector *groups = &b->objects.groups;
    const litryn_object_mark *was =
        groups->length ? (const litryn_object_mark *)groups->data + groups->length - 1 : NULL;
    m->asked = was ? litryn_optimizer_deeper(was->asked, m->asked) : m->asked;
    return litryn_vector_append(groups, m, 1);
}

/* The keep group from `from` is placed: its mark. */
static litryn_result group_put(litryn_optimizer_builder *b, const litryn_optimizer_group *from)
{
    litryn_object_mark m = {.from = *from, .asked = b->asked};
    return litryn_optimizer_mark_put(b, &m);
}

/* The first group whose text or an earlier one's could have met the block; their count for none. */
static size_t group_reached(const litryn_vector *groups, const litryn_paragraph_wrap *w)
{
    const litryn_object_mark *all = groups->data;
    size_t low = 0;
    size_t high = groups->length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (litryn_optimizer_asked(all[middle].asked, w->region, w->top))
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

/* The group placed with `paragraph` or with ones after it (litryn_object_mark). */
static size_t group_at(const litryn_vector *groups, size_t paragraph)
{
    const litryn_object_mark *all = groups->data;
    size_t low = 0;
    size_t high = groups->length;
    while (high - low > 1)
    {
        const size_t middle = low + (high - low) / 2;
        if (all[middle].from.paragraph <= paragraph)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

/* The first of the objects placed by their lines that no longer stands once the text is set again
 * from *start around a block at `w`: its line is set again, or it was placed by text the block
 * reaches. All after it go with it, and *start goes back to the first text set around one of them,
 * until none before is left that must go. The objects' count for none. */
static size_t objects_reached(const litryn_vector *objects, const litryn_paragraph_wrap *w,
                              size_t *start)
{
    const litryn_paragraph_object *all = objects->data;
    size_t first = objects->length;
    for (;;)
    {
        size_t at = objects->length;
        size_t from = *start;
        for (size_t i = 0; i < objects->length; ++i)
        {
            if (all[i].edge)
            {
                continue;
            }
            if (at == objects->length &&
                (all[i].group >= *start || litryn_optimizer_asked(all[i].asked, w->region, w->top)))
            {
                at = i;
            }
            if (at != objects->length && all[i].back < from)
            {
                from = all[i].back;
            }
        }
        if (at == first && from == *start)
        {
            return first;
        }
        first = at;
        *start = from;
    }
}

/* The objects from the result's `first` on, taken out with their blocks: those at a column's top or
 * foot only with `edges`. */
static void objects_take(litryn_optimizer_builder *b, size_t first, bool edges)
{
    litryn_vector *objects = &b->result->objects;
    litryn_paragraph_object *all = objects->data;
    if (first == objects->length)
    {
        return;
    }
    const size_t paragraph = all[first].paragraph;
    const size_t at = all[first].at;
    size_t kept = first;
    for (size_t i = first; i < objects->length; ++i)
    {
        if (all[i].edge && !edges)
        {
            all[kept++] = all[i];
        }
    }
    objects->length = kept;
    litryn_paragraph_wrap *wraps = b->result->wraps.data;
    litryn_block_owner *owners = b->objects.owners.data;
    kept = 0;
    for (size_t i = 0; i < b->result->wraps.length; ++i)
    {
        if ((owners[i].kind == LITRYN_BLOCK_LINE ||
             (edges && owners[i].kind == LITRYN_BLOCK_EDGE)) &&
            !litryn_object_before(owners[i].paragraph, owners[i].at, paragraph, at))
        {
            continue;
        }
        wraps[kept] = wraps[i];
        owners[kept++] = owners[i];
    }
    b->result->wraps.length = b->objects.owners.length = kept;
}

/* Paragraphs [from, past) are to be set as if they never were: where the flow gave them. */
static void floors_again(litryn_optimizer_builder *b, size_t from, size_t past)
{
    size_t *floors = b->floors.data;
    litryn_optimizer_cut *cuts = b->cuts.data;
    for (size_t i = from; i < past && i < b->floors.length; ++i)
    {
        floors[i] = litryn_paragraph_flow_start_region(b->given, i);
        cuts[i] = LITRYN_OPTIMIZER_UNCUT;
        b->floor_reasons[i] = LITRYN_PARAGRAPH_KEEP_NONE;
        b->floor_causes[i] = 0;
    }
}

void litryn_optimizer_objects_clear(litryn_optimizer_builder *b)
{
    litryn_optimizer_objects *o = &b->objects;
    floors_again(b, 0, SIZE_MAX);
    if (!o->flow)
    {
        return;
    }
    litryn_paragraph_wrap *wraps = b->result->wraps.data;
    litryn_block_owner *owners = o->owners.data;
    size_t kept = 0;
    for (size_t i = 0; i < o->owners.length; ++i)
    {
        if (owners[i].kind == LITRYN_BLOCK_GIVEN)
        {
            wraps[kept] = wraps[i];
            owners[kept++] = owners[i];
        }
    }
    b->result->wraps.length = o->owners.length = kept;
    b->result->objects.length = 0;
    o->groups.length = 0;
    o->on = o->end = 0;
    o->placed = (litryn_paragraph_depth){.end = INT64_MIN};
    litryn_optimizer_objects_blocks(b);
}

litryn_result litryn_optimizer_objects_keep(const litryn_optimizer_builder *b,
                                            litryn_plan_generation *r)
{
    litryn_vector_clear(&r->floors);
    litryn_vector_clear(&r->objects);
    litryn_vector_clear(&r->blocks);
    litryn_vector_clear(&r->owners);
    for (size_t i = 0; b->given && i < b->given->start_region_count; ++i)
    {
        const reuse_floor given = {.paragraph = i, .region = b->given->start_regions[i]};
        TRY(given.region ? litryn_vector_append(&r->floors, &given, 1) : LITRYN_OK);
    }
    if (!b->objects.flow)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_append(&r->objects, b->result->objects.data, b->result->objects.length));
    const litryn_paragraph_wrap *wraps = b->result->wraps.data;
    const litryn_block_owner *owners = b->objects.owners.data;
    for (size_t i = 0; i < b->result->wraps.length; ++i)
    {
        if (owners[i].kind != LITRYN_BLOCK_GIVEN)
        {
            TRY(litryn_vector_append(&r->blocks, &wraps[i], 1));
            TRY(litryn_vector_append(&r->owners, &owners[i], 1));
        }
    }
    return LITRYN_OK;
}

/* The marks from group `group` on go, of those it holds as they stood from the one of paragraph
 * `start` on: *again is what that was placed from. */
static void marks_cut(litryn_optimizer_builder *b, size_t group, size_t start,
                      litryn_optimizer_group *again)
{
    litryn_optimizer_objects *o = &b->objects;
    litryn_object_mark *mark = (litryn_object_mark *)o->groups.data + group;
    const size_t begin = mark->from.paragraph;
    if (mark->held && start > begin)
    {
        litryn_optimizer_held_group(b, start, again);
        mark->held = start - begin;
        mark->asked = litryn_optimizer_held_asked(b, begin, start);
        mark->asked = group ? litryn_optimizer_deeper(mark[-1].asked, mark->asked) : mark->asked;
        o->groups.length = group + 1;
        return;
    }
    *again = mark->from;
    o->groups.length = group;
}

void litryn_optimizer_text_again(litryn_optimizer_builder *b, litryn_optimizer_group *from,
                                 size_t last)
{
    litryn_optimizer_objects *o = &b->objects;
    if (o->flow)
    {
        const litryn_paragraph_object *all = b->result->objects.data;
        size_t first = b->result->objects.length;
        size_t start = from->paragraph;
        while (first && all[first - 1].group >= start)
        {
            --first;
            start = all[first].back < start ? all[first].back : start;
        }
        objects_take(b, first, true);
        litryn_optimizer_objects_blocks(b);
        o->on = 0;
        const size_t group = group_at(&o->groups, start);
        const litryn_object_mark *marks = o->groups.data;
        if (group < o->groups.length && start >= marks[group].from.paragraph &&
            start < marks[group].from.paragraph + (marks[group].held ? marks[group].held : 1))
        {
            marks_cut(b, group, start, from);
        }
    }
    while (last + 1 < b->breaks.paragraph_count && litryn_optimizer_kept_on(b, last))
    {
        ++last;
    }
    floors_again(b, from->paragraph, last + 1);
    litryn_optimizer_group_opens(b, from->cursor.region);
}

/* The text is placed again from group `group` of those placed, of those it holds as they stood from
 * the one of paragraph `start` on: nothing of it, or of what was tried past it to paragraph `last`,
 * holds, but where the objects placed had their groups moved on. */
static void groups_again(litryn_optimizer_builder *b, size_t group, size_t start, size_t last,
                         litryn_optimizer_group *again)
{
    marks_cut(b, group, start, again);
    litryn_optimizer_group_opens(b, again->cursor.region);
    if (!b->floors.length)
    {
        return;
    }
    floors_again(b, again->paragraph, last + 1);
    size_t *floors = b->floors.data;
    const litryn_paragraph_object *all = b->result->objects.data;
    for (size_t i = litryn_optimizer_object_slot(&b->result->objects, again->paragraph, 0);
         i < b->result->objects.length; ++i)
    {
        if (all[i].floor && all[i].group >= again->paragraph && all[i].group <= last &&
            all[i].floor > floors[all[i].group])
        {
            floors[all[i].group] = all[i].floor;
            b->floor_reasons[all[i].group] = LITRYN_PARAGRAPH_KEEP_WITH_NEXT;
            b->floor_causes[all[i].group] = all[i].paragraph;
        }
    }
}

/* The result's line the object stands at: its paragraph's first, or the one its byte is in.
 * SIZE_MAX for none. */
static size_t object_line(const litryn_optimizer_builder *b, const litryn_paragraph_object *o)
{
    const litryn_paragraph_optimizer_paragraph *p =
        (const litryn_paragraph_optimizer_paragraph *)b->result->paragraphs.data +
        (o->paragraph - b->result->held_paragraphs.held);
    const litryn_paragraph_optimizer_line *lines = b->result->lines.data;
    const size_t byte =
        litryn_typesetting_paragraph_at(&b->text, o->paragraph).logical_start + o->at;
    for (size_t i = 0; i < p->line_count; ++i)
    {
        const size_t line = p->first_line + i;
        if (i + 1 == p->line_count ||
            lines[litryn_optimizer_active_index(b->result, line)].selected.consumed_boundary > byte)
        {
            return line;
        }
    }
    return SIZE_MAX;
}

litryn_layout_unit litryn_optimizer_text_end(const litryn_optimizer_builder *b, size_t line,
                                             size_t region)
{
    const litryn_paragraph_optimizer_result *r = b->result;
    while (line-- > 0)
    {
        size_t slot = line;
        const litryn_paragraph_flow_line before =
            litryn_plan_ranges_held(&r->held_lines, line, &slot)
                ? litryn_optimizer_held_line(b, line)
                : ((const litryn_paragraph_optimizer_line *)r->lines.data)[slot].flow;
        if (before.region != region)
        {
            break;
        }
        if (before.above + before.below > 0)
        {
            return before.block_start + before.above + before.below;
        }
    }
    return INT64_MIN;
}

/* The lines `o`'s place is read from, its own `line`, its keep group's last paragraph `last`. */
static litryn_paragraph_object_lines object_lines(const litryn_optimizer_builder *b,
                                                  const litryn_paragraph_object *o, size_t line,
                                                  size_t last)
{
    const litryn_paragraph_optimizer_result *r = b->result;
    const litryn_paragraph_optimizer_line *lines = r->lines.data;
    const litryn_paragraph_flow_line *own = &lines[litryn_optimizer_active_index(r, line)].flow;
    litryn_paragraph_object_lines out = {
        .region = own->region,
        .next_region = own->region,
        .top = own->block_start,
        .next_top = own->block_start,
        .text_end = o->above ? litryn_optimizer_text_end(b, line, own->region) : INT64_MIN};
    const litryn_paragraph_optimizer_paragraph *p =
        (const litryn_paragraph_optimizer_paragraph *)r->paragraphs.data +
        (o->paragraph - r->held_paragraphs.held);
    if (!o->in_line && o->paragraph < last && p[1].line_count)
    {
        const litryn_paragraph_flow_line *next =
            &lines[litryn_optimizer_active_index(r, p[1].first_line)].flow;
        out.next_region = next->region;
        out.next_top = next->block_start;
    }
    return out;
}

/* Places *o, whose keep group `group` to `last` is placed. */
static litryn_result object_place(litryn_optimizer_builder *b, const litryn_optimizer_group *group,
                                  size_t last, litryn_paragraph_object *o,
                                  litryn_optimizer_group *again, bool *redo)
{
    litryn_optimizer_objects *own = &b->objects;
    const litryn_paragraph_objects *objects = own->flow->objects;
    const size_t line = object_line(b, o);
    if (line == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    o->lines = object_lines(b, o, line, last);
    if (o->lines.region >= own->flow->region_count)
    {
        return LITRYN_OK; /* It has no page: the pages the text still needs hold it. */
    }
    const size_t slot = litryn_optimizer_object_slot(&b->result->objects, o->paragraph, o->at);
    bool fits = true;
    o->region = o->lines.region;
    litryn_vector_clear(&own->blocks);
    TRY(objects->place(objects->user, &o->lines, b->result->objects.data, slot, o, &fits,
                       &own->blocks));
    o->blocks = own->blocks.length;
    const size_t opens =
        ((const litryn_paragraph_optimizer_line *)
             b->result->lines.data)[litryn_optimizer_active_index(b->result, group->line)]
            .flow.region;
    if (o->above && !fits && group->line && b->floors.length &&
        litryn_optimizer_line_region(b->result, group->line - 1) == opens)
    {
        /* With the text it stands over, to where both have room. */
        TRY(litryn_optimizer_group_on(b, group->paragraph, group->line, last,
                                      LITRYN_PARAGRAPH_KEEP_WITH_NEXT, o->paragraph));
        own->on = ((const size_t *)b->floors.data)[group->paragraph];
        --own->groups.length;
        *again = *group;
        *redo = true;
        return LITRYN_OK;
    }
    const litryn_object_mark *mark =
        (const litryn_object_mark *)own->groups.data + own->groups.length - 1;
    o->group = o->back = group->paragraph;
    o->floor = own->on;
    own->on = 0;
    o->asked = mark->asked;
    own->placed = o->edge ? own->placed : litryn_optimizer_deeper(own->placed, o->asked);
    ++b->report.work.objects_placed;
    const litryn_paragraph_wrap *blocks = own->blocks.data;
    size_t from = own->blocks.length ? group_reached(&own->groups, blocks) : own->groups.length;
    if (from == own->groups.length)
    {
        /* It stands past the text placed so far, or no text goes around it. */
        TRY(object_put(&b->result->objects, slot, o));
    }
    else
    {
        const litryn_object_mark *marks = own->groups.data;
        size_t start = marks[from].from.paragraph;
        if (marks[from].held)
        {
            /* Past them all, the next group's. */
            start = litryn_optimizer_held_reached(b, start, start + marks[from].held, blocks);
        }
        const size_t first =
            o->edge ? objects_reached(&b->result->objects, blocks, &start) : SIZE_MAX;
        from = group_at(&own->groups, start);
        o->back = marks[from].held ? start : marks[from].from.paragraph;
        TRY(object_put(&b->result->objects, slot, o));
        if (o->edge)
        {
            objects_take(b, first + (first >= slot), false);
        }
        groups_again(b, from, start, last, again);
        ++b->report.work.objects_around;
        *redo = true;
    }
    const litryn_block_owner owner = {.kind = o->edge ? LITRYN_BLOCK_EDGE : LITRYN_BLOCK_LINE,
                                      .paragraph = o->paragraph,
                                      .at = o->at};
    for (size_t i = 0; i < own->blocks.length; ++i)
    {
        TRY(block_put(b, &blocks[i], &owner));
    }
    litryn_optimizer_objects_blocks(b);
    return LITRYN_OK;
}

litryn_result litryn_optimizer_objects_place(litryn_optimizer_builder *b,
                                             const litryn_optimizer_group *group, size_t last,
                                             litryn_optimizer_group *again, bool *redo)
{
    const litryn_paragraph_objects *objects = b->objects.flow->objects;
    const litryn_vector *placed = &b->result->objects;
    *redo = false;
    TRY(group_put(b, group));
    litryn_optimizer_table *awaited = litryn_optimizer_table_awaited(b, last);
    if (awaited)
    {
        awaited->waiting |= objects->next(objects->user, group->paragraph) <= last;
        return LITRYN_OK;
    }
    for (size_t pi = objects->next(objects->user, group->paragraph); pi <= last;
         pi = objects->next(objects->user, pi + 1))
    {
        litryn_paragraph_object o = {0};
        for (size_t at = 0; objects->read(objects->user, pi, at, &o); at = o.at + 1)
        {
            const size_t slot = litryn_optimizer_object_slot(&b->result->objects, pi, o.at);
            const litryn_paragraph_object *there =
                slot < placed->length ? (const litryn_paragraph_object *)placed->data + slot : NULL;
            if (there && there->paragraph == pi && there->at == o.at)
            {
                continue;
            }
            TRY(object_place(b, group, last, &o, again, redo));
            if (*redo)
            {
                return LITRYN_OK;
            }
            o = (litryn_paragraph_object){.at = o.at};
        }
    }
    b->objects.on = 0; /* It went on past every region. */
    return LITRYN_OK;
}
