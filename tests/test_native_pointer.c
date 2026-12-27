/* What a pointer finds on a page and where a selection's focus goes, against a scan of every
 * region: a text on two pages with two notes under it, a frame whose words lie over the text's,
 * words that are read and not written, and a page the text is not on. */
#include "native_pointer.h"
#include "test.h"
#include "test_page_boxes.h"
#include <stdio.h>
#include <string.h>

enum
{
    PAGES = 3,
    TEXT = 0,
    FIRST_NOTE = 1,
    SECOND_NOTE = 2,
    FRAME = 3,
    NO_TEXT = 4
};

static const litryn_inspection_identity identity = {1, 2, 3, 4, 5, 100};

static const litryn_line_box lines[] = {/* The first page: the text's two paragraphs, */
                                        {10, 10, 60, 50, 0, 0, 0},
                                        {10, 10, 60, 50, 0, 1, 0},
                                        /* its notes, */
                                        {10, 60, 60, 90, 0, 2, 0},
                                        {10, 60, 60, 90, 0, 3, 0},
                                        /* and the frame over it. */
                                        {25, 10, 95, 50, 0, 4, 1},
                                        {25, 10, 95, 50, 0, 5, 1},
                                        /* The second: the text goes on beside a page number. */
                                        {10, 10, 60, 90, 1, 6, 2},
                                        {10, 90, 60, 100, 1, 7, 2},
                                        /* The third is the frame's alone. */
                                        {10, 10, 60, 90, 2, 8, 3}};

/* A region each, and a cell where it is written: its text and its target. */
static const struct
{
    size_t line, text, target, start;
    litryn_i64 left, top, right, bottom;
} rows[] = {{0, TEXT, 0, 0, 10, 10, 20, 20},       {0, TEXT, 0, 1, 20, 10, 30, 20},
            {0, TEXT, 0, 2, 30, 10, 40, 20},       {1, TEXT, 1, 5, 10, 25, 20, 35},
            {1, TEXT, 1, 6, 20, 25, 30, 35},       {2, FIRST_NOTE, 2, 3, 10, 62, 20, 70},
            {2, FIRST_NOTE, 2, 4, 20, 62, 30, 70}, {3, SECOND_NOTE, 3, 8, 10, 74, 20, 82},
            {4, FRAME, 4, 10, 25, 10, 35, 20},     {5, NO_TEXT, SIZE_MAX, 0, 70, 30, 80, 40},
            {6, TEXT, 1, 7, 10, 12, 20, 22},       {7, NO_TEXT, SIZE_MAX, 0, 30, 92, 40, 98},
            {8, FRAME, 5, 11, 10, 10, 20, 20}};

#define COUNT(a) (sizeof(a) / sizeof(*(a)))

/* A region found, or none. */
typedef struct answer
{
    size_t regions, first, target;
    litryn_inspection_edit_state state;
    litryn_native_edit_hit caret;
} answer;

static bool counts(size_t i, const litryn_native_point *at, size_t text)
{
    const litryn_line_box *line = &lines[rows[i].line];
    return line->page == at->page && (at->frame == SIZE_MAX || line->frame == at->frame) &&
           (text == NO_TEXT || rows[i].text == text);
}

static litryn_inspection_edit_state state_of(size_t i)
{
    return rows[i].text == NO_TEXT ? LITRYN_INSPECTION_EDIT_READONLY
                                   : LITRYN_INSPECTION_EDIT_TARGET;
}

/* The union of the regions a point is in. */
static answer standing(const litryn_native_point *at, size_t text)
{
    answer a = {.first = SIZE_MAX};
    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        if (!counts(i, at, text) || at->x < rows[i].left || at->x >= rows[i].right ||
            at->y < rows[i].top || at->y >= rows[i].bottom)
        {
            continue;
        }
        const size_t target = rows[i].text == NO_TEXT ? 0 : rows[i].target;
        if (!a.regions++)
        {
            a.first = i;
            a.state = state_of(i);
            a.target = target;
        }
        else if (a.state != state_of(i) || a.target != target)
        {
            a.state = LITRYN_INSPECTION_EDIT_MIXED;
            a.target = 0;
        }
    }
    return a;
}

/* Moves the point into the nearest region: first of those whose line's box holds it, then the
 * least far down or up, then across. False for none, or for two alike that are not one text's
 * paragraph. */
static bool nearest(litryn_native_point *at, size_t text)
{
    size_t best = SIZE_MAX;
    bool alike = false;
    long long far[3] = {0};
    litryn_native_point to = *at;
    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        if (!counts(i, at, text))
        {
            continue;
        }
        const litryn_line_box *line = &lines[rows[i].line];
        const litryn_i64 x = at->x < rows[i].left     ? rows[i].left
                             : at->x >= rows[i].right ? rows[i].right - 1
                                                      : at->x;
        const litryn_i64 y = at->y < rows[i].top       ? rows[i].top
                             : at->y >= rows[i].bottom ? rows[i].bottom - 1
                                                       : at->y;
        const long long own[3] = {!(at->x >= line->left && at->x < line->right &&
                                    at->y >= line->top && at->y < line->bottom),
                                  y > at->y ? y - at->y : at->y - y,
                                  x > at->x ? x - at->x : at->x - x};
        int order = 0;
        for (size_t k = 0; k < 3 && !order; ++k)
        {
            order = (own[k] > far[k]) - (own[k] < far[k]);
        }
        if (best == SIZE_MAX || order < 0)
        {
            best = i;
            memcpy(far, own, sizeof(far));
            to.x = x;
            to.y = y;
            alike = false;
        }
        else if (!order && (rows[i].text == NO_TEXT || rows[i].target != rows[best].target))
        {
            alike = true;
        }
    }
    if (best != SIZE_MAX)
    {
        *at = to;
    }
    return best != SIZE_MAX && !alike;
}

static answer expected(const litryn_native_edit *edit, litryn_native_point at, size_t text)
{
    answer a = standing(&at, text);
    const litryn_i64 from = at.x;
    bool past = false;
    if (!a.regions && at.nearest && nearest(&at, text))
    {
        a = standing(&at, text);
        past = from > at.x;
    }
    if (a.state == LITRYN_INSPECTION_EDIT_TARGET)
    {
        const size_t frame =
            text != NO_TEXT && at.frame == SIZE_MAX ? lines[rows[a.first].line].frame : at.frame;
        CHECK(litryn_native_edit_frame_point(edit, identity, a.target, frame, at.page, at.x, at.y,
                                             &a.caret) == LITRYN_OK);
        if (past && a.caret.outcome == LITRYN_NATIVE_EDIT_CARET)
        {
            CHECK(litryn_native_edit_past_line_end(edit, identity, a.caret.stop.id, &a.caret) ==
                  LITRYN_OK);
        }
    }
    return a;
}

/* The left stop of the first cell written in each text. */
static size_t stop_in(size_t text)
{
    size_t cell = 0;
    for (size_t i = 0; rows[i].text != text; ++i)
    {
        cell += rows[i].text != NO_TEXT;
    }
    return 2 * cell;
}

static litryn_native_edit_hit caret_at(const litryn_native_pointer *p, size_t page, litryn_i64 x,
                                       litryn_i64 y, size_t within)
{
    litryn_native_pointed found;
    CHECK(
        litryn_native_pointer_find(
            p,
            (litryn_native_point){
                .page = page, .x = x, .y = y, .frame = SIZE_MAX, .nearest = true, .within = within},
            &found) == LITRYN_OK);
    return found.caret;
}

int main(void)
{
    litryn_page_box pages[PAGES];
    test_page_boxes(pages, PAGES);
    litryn_native_edit_cell cells[COUNT(rows)];
    litryn_inspection_region regions[COUNT(rows)];
    size_t contributors[COUNT(rows)] = {0};
    size_t count = 0;
    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        const bool written = rows[i].text != NO_TEXT;
        regions[i] = (litryn_inspection_region){.left = rows[i].left,
                                                .top = rows[i].top,
                                                .right = rows[i].right,
                                                .bottom = rows[i].bottom,
                                                .page = (litryn_u32)lines[rows[i].line].page,
                                                .line = (litryn_u32)rows[i].line,
                                                .cluster = i,
                                                .first_contributor = (litryn_u32)i,
                                                .contributor_count = 1,
                                                .kind = LITRYN_INSPECTION_CELL,
                                                .edit_state = state_of(i),
                                                .edit_target = written ? rows[i].target : 0};
        if (written)
        {
            cells[count++] = (litryn_native_edit_cell){.target = rows[i].target,
                                                       .navigation_group = rows[i].text,
                                                       .page = (litryn_u32)lines[rows[i].line].page,
                                                       .line = (litryn_u32)rows[i].line,
                                                       .cluster = i,
                                                       .start = rows[i].start,
                                                       .length = 1,
                                                       .left = rows[i].left,
                                                       .top = rows[i].top,
                                                       .right = rows[i].right,
                                                       .bottom = rows[i].bottom};
        }
    }
    const litryn_inspection_component component = {SIZE_MAX, 1};
    const litryn_inspection_descriptors inspected = {.identity = identity,
                                                     .pages = PAGES,
                                                     .lines = COUNT(lines),
                                                     .clusters = COUNT(rows),
                                                     .components = &component,
                                                     .component_count = 1,
                                                     .regions = regions,
                                                     .region_count = COUNT(rows),
                                                     .contributors = contributors,
                                                     .contributor_count = COUNT(rows),
                                                     .edit_target_count = 6,
                                                     .page_boxes = pages,
                                                     .framed = true,
                                                     .line_boxes = lines};
    const litryn_native_edit_descriptors edited = {.identity = identity,
                                                   .targets = 6,
                                                   .pages = PAGES,
                                                   .lines = COUNT(lines),
                                                   .clusters = COUNT(rows),
                                                   .cells = cells,
                                                   .count = count,
                                                   .page_boxes = pages,
                                                   .framed = true,
                                                   .line_boxes = lines};
    litryn_inspection_limits il = {100, 1000000, 10, 10000, 100, 100, false, false, 0};
    const litryn_native_edit_limits el = {100,    1000, 1000, 1000000, 10000, 100,
                                          100000, 100,  100,  100,     false, false};
    test_allocator_state memory = {0};
    litryn_native_inspection *view = NULL;
    litryn_native_edit *edit = NULL;
    CHECK(litryn_native_inspection_create(test_allocator_make(&memory), &inspected, il, &view) ==
              LITRYN_OK &&
          litryn_native_edit_create(test_allocator_make(&memory), &edited, el, &edit) == LITRYN_OK);
    size_t scratch[COUNT(rows)];
    size_t components[COUNT(rows)];
    litryn_native_pointer p = {.view = view,
                               .edit = edit,
                               .identity = identity,
                               .scratch = {scratch, COUNT(rows)},
                               .components = components,
                               .capacity = COUNT(rows)};
    const size_t attempts = memory.attempts;
    size_t points = 0;
    size_t carets = 0;
    for (size_t text = 0; text <= NO_TEXT; ++text)
    {
        for (size_t frame = 0; frame < 5; ++frame)
        {
            for (size_t page = 0; page < PAGES; ++page)
            {
                for (litryn_i64 y = -5; y < 105; ++y)
                {
                    for (litryn_i64 x = -5; x < 105; ++x)
                    {
                        litryn_native_point at = {.page = page,
                                                  .x = x,
                                                  .y = y,
                                                  .frame = frame < 4 ? frame : SIZE_MAX,
                                                  .nearest = (x + y) % 5 != 0,
                                                  .within =
                                                      text < NO_TEXT ? stop_in(text) : SIZE_MAX};
                        const answer a = expected(edit, at, text);
                        litryn_native_pointed found;
                        CHECK(litryn_native_pointer_find(&p, at, &found) == LITRYN_OK);
                        CHECK(found.hit.region_count == a.regions &&
                              found.hit.edit_state == a.state &&
                              found.hit.edit_target == a.target &&
                              (!a.regions || found.hit.first_region == a.first));
                        CHECK(found.caret.outcome == a.caret.outcome &&
                              found.caret.stop.id == a.caret.stop.id && found.work);
                        const bool caret = found.caret.outcome == LITRYN_NATIVE_EDIT_CARET;
                        /* A selection's own text alone. */
                        CHECK(!caret || text == NO_TEXT ||
                              litryn_native_edit_same_text(edit, at.within, found.caret.stop.id));
                        carets += caret;
                        ++points;
                    }
                }
            }
        }
    }
    CHECK(carets && carets < points);

    /* Over a note, the text's last line on the page; over the text, the note's first. */
    litryn_native_edit_hit h = caret_at(&p, 0, 12, 65, stop_in(TEXT));
    CHECK(h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 6);
    h = caret_at(&p, 0, 28, 65, stop_in(TEXT));
    CHECK(h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 9);
    h = caret_at(&p, 0, 28, 12, stop_in(FIRST_NOTE));
    CHECK(h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 13);
    h = caret_at(&p, 0, 12, 65, stop_in(SECOND_NOTE));
    CHECK(h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 14);
    /* Where the frame lies over the text each has its own there, and a press none. */
    h = caret_at(&p, 0, 32, 15, stop_in(TEXT));
    CHECK(h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 4);
    h = caret_at(&p, 0, 32, 15, stop_in(FRAME));
    CHECK(h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 17);
    CHECK(caret_at(&p, 0, 32, 15, SIZE_MAX).outcome == LITRYN_NATIVE_EDIT_NONE);
    /* A page the text is not on. */
    CHECK(caret_at(&p, 2, 12, 15, stop_in(TEXT)).outcome == LITRYN_NATIVE_EDIT_NONE);

    for (size_t anchor = 0; anchor < 2 * count; ++anchor)
    {
        for (size_t focus = 0; focus < 2 * count; ++focus)
        {
            litryn_native_edit_stop to;
            CHECK(litryn_native_edit_stop_get(edit, identity, focus, &to) == LITRYN_OK &&
                  litryn_native_pointer_focus(&p, anchor, focus, &h) == LITRYN_OK);
            const litryn_native_edit_hit there =
                caret_at(&p, to.page, to.x, (to.top + to.bottom) / 2, anchor);
            CHECK(cells[anchor / 2].navigation_group == cells[focus / 2].navigation_group
                      ? h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == focus && !h.visits
                      : h.outcome == there.outcome && h.stop.id == there.stop.id && h.visits);
        }
    }
    CHECK(memory.attempts == attempts);

    /* Refused, it leaves its outputs. */
    litryn_native_pointed kept = {.work = 77};
    const litryn_native_point over = {.x = 15, .y = 65, .frame = SIZE_MAX, .nearest = true};
    litryn_native_point unknown = over;
    unknown.within = 2 * count;
    CHECK(litryn_native_pointer_find(&p, unknown, &kept) == LITRYN_ERROR_INVALID_ARGUMENT &&
          kept.work == 77 && litryn_native_pointer_find(NULL, over, &kept) != LITRYN_OK &&
          litryn_native_pointer_find(&p, over, NULL) != LITRYN_OK &&
          litryn_native_pointer_focus(&p, 0, 2 * count, &h) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_native_inspection *narrow = NULL;
    il.query_visits = 1;
    CHECK(litryn_native_inspection_create(test_allocator_make(&memory), &inspected, il, &narrow) ==
          LITRYN_OK);
    p.view = narrow;
    CHECK(litryn_native_pointer_find(&p, over, &kept) == LITRYN_ERROR_LIMIT && kept.work == 77);
    litryn_native_inspection_destroy(narrow);
    litryn_native_inspection_destroy(view);
    litryn_native_edit_destroy(edit);
    CHECK(!memory.live_count && !memory.metadata_error);
    printf("PASS %zu points of overlapping texts, %zu with a caret, and each stop as another's "
           "selection's focus\n",
           points, carets);
    return 0;
}
