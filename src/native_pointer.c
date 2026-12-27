#include "native_pointer.h"

#include <stdint.h>

#define TRY(x) \
    do \
    { \
        const litryn_result pointer_result_ = (x); \
        if (pointer_result_ != LITRYN_OK) \
        { \
            return pointer_result_; \
        } \
    } while (0)

/* One text's targets among the regions, the one asked for last kept with its answer. */
typedef struct text_words
{
    const litryn_native_edit *edit;
    size_t group, target;
    bool held;
} text_words;

static bool text_holds(void *context, size_t target)
{
    text_words *t = context;
    if (target != t->target)
    {
        t->target = target;
        t->held = litryn_native_edit_target_group(t->edit, target) == t->group;
    }
    return t->held;
}

static litryn_result hit_at(const litryn_native_pointer *p, const litryn_native_point *at,
                            const litryn_inspection_words *words, litryn_native_pointed *out)
{
    TRY(litryn_native_inspection_frame_hit(p->view, p->identity, at->frame, at->page, at->x, at->y,
                                           words, p->scratch, p->components, p->capacity,
                                           &out->hit));
    out->work += out->hit.visits;
    return LITRYN_OK;
}

/* The frame a region's line is set in, SIZE_MAX where lines have none. */
static size_t region_frame(const litryn_native_inspection *v, size_t region)
{
    litryn_inspection_region r;
    litryn_line_box line;
    size_t page = 0;
    return litryn_native_inspection_region(v, region, &r) == LITRYN_OK &&
                   litryn_native_inspection_line_box(v, r.line, &page, &line) == LITRYN_OK
               ? line.frame
               : SIZE_MAX;
}

litryn_result litryn_native_pointer_find(const litryn_native_pointer *p, litryn_native_point at,
                                         litryn_native_pointed *out)
{
    if (!p || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    text_words text = {.edit = p->edit, .target = SIZE_MAX};
    const litryn_inspection_words own = {text_holds, &text};
    const litryn_inspection_words *words = NULL;
    if (at.within != SIZE_MAX)
    {
        litryn_native_edit_stop stop;
        TRY(litryn_native_edit_stop_get(p->edit, p->identity, at.within, &stop));
        text.group = litryn_native_edit_target_group(p->edit, stop.target);
        words = &own;
    }
    litryn_native_pointed found = {0};
    TRY(hit_at(p, &at, words, &found));
    bool past = false; /* The point is right of the nearest region. */
    if (at.nearest && !found.hit.region_count)
    {
        bool any = false;
        size_t work = 0;
        const litryn_i64 from = at.x;
        TRY(litryn_native_inspection_frame_nearest(p->view, p->identity, at.frame, at.page, at.x,
                                                   at.y, words, &at.x, &at.y, &any, &work));
        found.work += work;
        if (any)
        {
            past = from > at.x;
            TRY(hit_at(p, &at, words, &found));
        }
    }
    if (found.hit.edit_state == LITRYN_INSPECTION_EDIT_TARGET)
    {
        if (words && at.frame == SIZE_MAX)
        {
            /* Where frames lie over one another only the text's own answers. */
            at.frame = region_frame(p->view, found.hit.first_region);
        }
        TRY(litryn_native_edit_frame_point(p->edit, p->identity, found.hit.edit_target, at.frame,
                                           at.page, at.x, at.y, &found.caret));
        found.work += found.caret.visits;
    }
    if (past && found.caret.outcome == LITRYN_NATIVE_EDIT_CARET)
    {
        TRY(litryn_native_edit_past_line_end(p->edit, p->identity, found.caret.stop.id,
                                             &found.caret));
        found.work += found.caret.visits;
    }
    *out = found;
    return LITRYN_OK;
}

static litryn_i64 middle(litryn_i64 a, litryn_i64 b)
{
    return a / 2 + b / 2 + (a % 2 + b % 2) / 2;
}

litryn_result litryn_native_pointer_focus(const litryn_native_pointer *p, size_t anchor,
                                          size_t focus, litryn_native_edit_hit *out)
{
    if (!p || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_native_edit_stop from;
    litryn_native_edit_stop to;
    TRY(litryn_native_edit_stop_get(p->edit, p->identity, anchor, &from));
    TRY(litryn_native_edit_stop_get(p->edit, p->identity, focus, &to));
    if (litryn_native_edit_same_text(p->edit, anchor, focus))
    {
        *out = (litryn_native_edit_hit){.outcome = LITRYN_NATIVE_EDIT_CARET, .stop = to};
        return LITRYN_OK;
    }
    litryn_i64 ends[4]; /* The caret's there, whose middle is the point. */
    TRY(litryn_native_edit_stop_ends(p->edit, p->identity, focus, ends));
    litryn_native_pointed found;
    TRY(litryn_native_pointer_find(p,
                                   (litryn_native_point){.page = to.page,
                                                         .x = middle(ends[0], ends[2]),
                                                         .y = middle(ends[1], ends[3]),
                                                         .frame = SIZE_MAX,
                                                         .nearest = true,
                                                         .within = anchor},
                                   &found));
    found.caret.visits = found.work;
    *out = found.caret;
    return LITRYN_OK;
}
