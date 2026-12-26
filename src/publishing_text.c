/* A text's pages and frames in runs, and the view of the graph that has no others. */
#include "publishing_text.h"

#include "litryn/vector.h"
#include "publishing_internal.h"
#include <stdlib.h>
#include <string.h>

static const litryn_text_run *rows_of(const litryn_text_runs *r)
{
    return r->rows ? r->rows : &r->only;
}

/* The last run that begins at or before `number`, the text's with `own`, SIZE_MAX for none. Runs
 * of pages ascend by both numbers, runs of frames by the text's. */
static size_t run_at(const litryn_text_runs *r, size_t number, bool own)
{
    const litryn_text_run *rows = rows_of(r);
    size_t lo = 0;
    size_t hi = r->run_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if ((own ? rows[mid].own : rows[mid].first) <= number)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo - 1;
}

static size_t whole_of(const litryn_text_runs *r, size_t own)
{
    if (own >= r->count)
    {
        return SIZE_MAX;
    }
    const litryn_text_run *row = rows_of(r) + run_at(r, own, true);
    return row->first + (own - row->own);
}

size_t litryn_text_stand_page(const litryn_text_stand *s, litryn_text_page page)
{
    return whole_of(&s->pages, page.own);
}

size_t litryn_text_stand_frame(const litryn_text_stand *s, litryn_text_frame frame)
{
    return whole_of(&s->frames, frame.own);
}

size_t litryn_text_stand_before(const litryn_text_stand *s, size_t page)
{
    const size_t at = run_at(&s->pages, page, false);
    if (at == SIZE_MAX)
    {
        return 0;
    }
    const litryn_text_run *row = rows_of(&s->pages) + at;
    const size_t past = page - row->first;
    return row->own + (past < row->count ? past : row->count);
}

litryn_text_page litryn_text_stand_own(const litryn_text_stand *s, size_t page)
{
    const size_t own = page == SIZE_MAX ? SIZE_MAX : litryn_text_stand_before(s, page);
    return (litryn_text_page){whole_of(&s->pages, own) == page ? own : SIZE_MAX};
}

/* The frames of its flow are a text's last. */
litryn_text_frame litryn_text_stand_own_frame(const litryn_text_stand *s, size_t frame)
{
    const litryn_text_run *rows = rows_of(&s->frames);
    for (size_t i = s->frames.run_count; i > 0; --i)
    {
        const litryn_text_run *row = rows + i - 1;
        if (frame >= row->first && frame - row->first < row->count)
        {
            return (litryn_text_frame){row->own + (frame - row->first)};
        }
    }
    return (litryn_text_frame){SIZE_MAX};
}

/* Room for `most` runs, one of them held in place. */
static litryn_result runs_room(litryn_allocator allocator, size_t most, litryn_text_runs *out)
{
    *out = (litryn_text_runs){0};
    if (most < 2)
    {
        return LITRYN_OK;
    }
    if (most > SIZE_MAX / sizeof(litryn_text_run))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_allocate(allocator, most * sizeof(litryn_text_run), _Alignof(litryn_text_run),
                        (void **)&out->rows));
    out->capacity = most;
    return LITRYN_OK;
}

static void runs_free(litryn_allocator allocator, litryn_text_runs *r)
{
    if (r->rows)
    {
        litryn_deallocate(allocator, r->rows, r->capacity * sizeof(litryn_text_run),
                          _Alignof(litryn_text_run));
    }
    *r = (litryn_text_runs){0};
}

/* The publication's numbers [first, first + count) after those `r` has. */
static void run_add(litryn_text_runs *r, size_t first, size_t count)
{
    litryn_text_run *rows = r->rows ? r->rows : &r->only;
    litryn_text_run *last = r->run_count ? rows + r->run_count - 1 : NULL;
    if (last && last->first + last->count == first)
    {
        last->count += count;
    }
    else
    {
        rows[r->run_count++] = (litryn_text_run){.own = r->count, .first = first, .count = count};
    }
    r->count += count;
}

static int run_order(const void *left, const void *right)
{
    const size_t a = ((const litryn_text_run *)left)->first;
    const size_t b = ((const litryn_text_run *)right)->first;
    return (a > b) - (a < b);
}

/* The runs added in any order, some of them the same pages, as the publication has them. */
static void runs_settle(litryn_text_runs *r)
{
    if (r->run_count < 2)
    {
        return;
    }
    const size_t found = r->run_count;
    qsort(r->rows, found, sizeof(litryn_text_run), run_order);
    r->run_count = r->count = 0;
    size_t end = 0; /* Past the last page taken. */
    for (size_t i = 0; i < found; ++i)
    {
        const litryn_text_run row = r->rows[i];
        const size_t first = i && row.first < end ? end : row.first;
        if (row.first + row.count > first)
        {
            end = row.first + row.count;
            run_add(r, first, end - first);
        }
    }
}

litryn_result litryn_text_stand_make(litryn_allocator allocator, const litryn_publishing *m,
                                     size_t story, litryn_text_stand *out)
{
    if (!m || m->stand || !out || story >= litryn_publish_story_count(m))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_text_stand){0};
    const litryn_publishing_sequence *flow = NULL;
    const size_t first = litryn_publishing_story_at(m, story).first_frame;
    size_t written = 0;
    for (size_t at = first; at != SIZE_MAX; ++written)
    {
        const litryn_publishing_frame_view f = litryn_publishing_frame_at(m, at);
        if (!f.definition || f.story != story || written > m->frames.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (f.definition->generated)
        {
            flow = (const litryn_publishing_sequence *)m->sequences.data + f.definition->sequence;
            break;
        }
        at = f.next;
    }
    TRY(runs_room(allocator, written + (flow != NULL), &out->frames));
    const litryn_result r =
        runs_room(allocator, written + (flow ? flow->boundary_count + 1 : 0), &out->pages);
    if (r != LITRYN_OK)
    {
        litryn_text_stand_destroy(allocator, out);
        return r;
    }
    size_t at = first;
    for (size_t i = 0; i < written; ++i)
    {
        const litryn_publishing_frame_view f = litryn_publishing_frame_at(m, at);
        run_add(&out->frames, at, 1);
        if (f.page < m->page_count)
        {
            run_add(&out->pages, f.page, 1);
        }
        at = f.next;
    }
    for (size_t j = 0; flow && j <= flow->boundary_count; ++j)
    {
        const occurrence_range range = litryn_publish_occurrence_range(m, flow, j);
        if (range.count)
        {
            run_add(&out->pages, range.page, range.count);
        }
    }
    if (flow)
    {
        run_add(&out->frames, flow->first_frame, flow->occurrences);
    }
    runs_settle(&out->pages);
    return LITRYN_OK;
}

void litryn_text_stand_destroy(litryn_allocator allocator, litryn_text_stand *s)
{
    if (s)
    {
        runs_free(allocator, &s->pages);
        runs_free(allocator, &s->frames);
    }
}

static litryn_result runs_copy(litryn_allocator allocator, const litryn_text_runs *from,
                               litryn_text_runs *out)
{
    TRY(runs_room(allocator, from->run_count, out));
    memcpy(out->rows ? out->rows : &out->only, rows_of(from),
           from->run_count * sizeof(litryn_text_run));
    out->run_count = from->run_count;
    out->count = from->count;
    return LITRYN_OK;
}

litryn_result litryn_text_stand_copy(litryn_allocator allocator, const litryn_text_stand *from,
                                     litryn_text_stand *out)
{
    *out = (litryn_text_stand){0};
    litryn_result r = runs_copy(allocator, &from->pages, &out->pages);
    r = r == LITRYN_OK ? runs_copy(allocator, &from->frames, &out->frames) : r;
    if (r != LITRYN_OK)
    {
        litryn_text_stand_destroy(allocator, out);
    }
    return r;
}

/* The text's own rows of the graph: its frames, one of each side its flow uses, itself, and the
 * objects standing in it. */
static litryn_result text_rows(litryn_publishing *view, size_t story)
{
    const litryn_publishing *base = view->borrowed;
    const litryn_text_stand *stand = view->stand;
    for (size_t i = 0; i < stand->frames.count; ++i)
    {
        const litryn_publishing_frame_view f =
            litryn_publishing_frame_at(base, whole_of(&stand->frames, i));
        if (!f.definition || f.story != story)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (f.definition->generated)
        {
            break;
        }
        litryn_publishing_frame own = *f.definition;
        own.story = 0;
        own.own_page = litryn_text_stand_own(stand, f.page).own;
        own.own_next = i + 1 < stand->frames.count ? i + 1 : SIZE_MAX;
        TRY(litryn_vector_append(&view->frames, &own, 1));
    }
    view->source_frame_count = view->frames.length;
    view->generated_frame_count = stand->frames.count - view->frames.length;
    const litryn_publishing_frame *bodies = base->body_frames.data;
    for (size_t i = 0; view->generated_frame_count && i < base->body_frames.length; ++i)
    {
        if (bodies[i].story == story)
        {
            litryn_publishing_frame own = bodies[i];
            own.story = 0;
            TRY(litryn_vector_append(&view->body_frames, &own, 1));
        }
    }
    litryn_publishing_story text = *litryn_publishing_story_at(base, story).definition;
    text.first_frame = stand->frames.count ? 0 : SIZE_MAX;
    text.columns.first_baseline =
        litryn_text_stand_own_frame(stand, text.columns.first_baseline).own;
    TRY(litryn_vector_append(&view->stories, &text, 1));
    const litryn_publishing_anchor_wrap *wraps = base->anchor_wraps.data;
    for (size_t i = 0; i < base->anchor_wraps.length; ++i)
    {
        if (wraps[i].story == story)
        {
            litryn_publishing_anchor_wrap own = wraps[i];
            own.story = 0;
            own.frame = litryn_text_stand_own_frame(stand, own.frame).own;
            own.page = litryn_text_stand_own(stand, own.page).own;
            TRY(litryn_vector_append(&view->anchor_wraps, &own, 1));
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publishing_text_view(litryn_allocator allocator, const litryn_publishing *base,
                                          size_t story, const litryn_text_stand *stand,
                                          litryn_publishing **out)
{
    if (!base || base->borrowed || !stand || !out || story >= litryn_publish_story_count(base))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    litryn_publishing *view = NULL;
    TRY(litryn_allocate(allocator, sizeof(*view), _Alignof(litryn_publishing), (void **)&view));
    *view = *base;
    view->allocator = allocator;
    view->borrowed = base;
    view->stand = stand;
    view->stand_story = story;
    view->page_count = stand->pages.count;
    view->frames = view->body_frames = view->stories = view->anchor_wraps = (litryn_vector){0};
    litryn_result r = litryn_vector_init(&view->frames, allocator, sizeof(litryn_publishing_frame),
                                         _Alignof(litryn_publishing_frame));
    r = r == LITRYN_OK
            ? litryn_vector_init(&view->body_frames, allocator, sizeof(litryn_publishing_frame),
                                 _Alignof(litryn_publishing_frame))
            : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&view->stories, allocator, sizeof(litryn_publishing_story),
                                 _Alignof(litryn_publishing_story))
            : r;
    r = r == LITRYN_OK ? litryn_vector_init(&view->anchor_wraps, allocator,
                                            sizeof(litryn_publishing_anchor_wrap),
                                            _Alignof(litryn_publishing_anchor_wrap))
                       : r;
    r = r == LITRYN_OK ? text_rows(view, story) : r;
    if (r != LITRYN_OK)
    {
        litryn_publishing_destroy(view);
        return r;
    }
    *out = view;
    return LITRYN_OK;
}

void litryn_publish_text_view_free(litryn_publishing *view)
{
    litryn_vector_destroy(&view->frames);
    litryn_vector_destroy(&view->body_frames);
    litryn_vector_destroy(&view->stories);
    litryn_vector_destroy(&view->anchor_wraps);
}

litryn_publishing_frame_view litryn_publish_text_frame(const litryn_publishing *m, size_t own)
{
    litryn_publishing_frame_view f =
        litryn_publishing_frame_at(m->borrowed, whole_of(&m->stand->frames, own));
    const litryn_publishing_frame *sides = m->body_frames.data;
    size_t k = 0;
    while (f.definition && k < m->body_frames.length &&
           sides[k].column_set != f.definition->column_set)
    {
        ++k;
    }
    if (!f.definition || k == m->body_frames.length)
    {
        return (litryn_publishing_frame_view){0};
    }
    f.definition = sides + k;
    f.page = litryn_text_stand_own(m->stand, f.page).own;
    f.next = own + 1 < litryn_publish_frame_count(m) ? own + 1 : SIZE_MAX;
    return f;
}

size_t litryn_publishing_whole_page(const litryn_publishing **graph, size_t page)
{
    const litryn_text_stand *stand = (*graph)->stand;
    *graph = stand ? (*graph)->borrowed : *graph;
    return stand ? whole_of(&stand->pages, page) : page;
}

size_t litryn_publishing_whole_frame(const litryn_publishing **graph, size_t frame)
{
    const litryn_text_stand *stand = (*graph)->stand;
    *graph = stand ? (*graph)->borrowed : *graph;
    return stand ? whole_of(&stand->frames, frame) : frame;
}

size_t litryn_publish_own_frame(const litryn_publishing *m, size_t frame)
{
    return m->stand ? litryn_text_stand_own_frame(m->stand, frame).own : frame;
}
