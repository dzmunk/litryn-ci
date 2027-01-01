#include "page_line_boxes.h"
#include <stdint.h>
#include <string.h>

/* One allocation: this header, the boxes, then the end of each run of them (run_count of the
 * `count` there is room for, none before the first asking). */
struct litryn_page_line_boxes
{
    litryn_allocator allocator;
    size_t references, count, run_count;
    litryn_u64 number;
    bool valid; /* Each box has an extent; known with the runs. */
    litryn_line_box boxes[];
};

static litryn_u32 *run_ends(const litryn_page_line_boxes *c)
{
    return (litryn_u32 *)(void *)(c->boxes + c->count);
}

/* The bytes a chunk of n boxes takes, SIZE_MAX past what it can hold. */
static size_t chunk_bytes(size_t n)
{
    const size_t each = sizeof(litryn_line_box) + sizeof(litryn_u32);
    return n > UINT32_MAX || n > (SIZE_MAX - sizeof(litryn_page_line_boxes)) / each
               ? SIZE_MAX
               : sizeof(litryn_page_line_boxes) + n * each;
}

litryn_result litryn_page_line_boxes_create(litryn_allocator a, size_t n,
                                            const litryn_page_line_boxes **chunk,
                                            litryn_line_box **boxes)
{
    const size_t bytes = chunk_bytes(n);
    if (!n || !chunk || !boxes || bytes == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_page_line_boxes *c = NULL;
    const litryn_result r =
        litryn_allocate(a, bytes, _Alignof(litryn_page_line_boxes), (void **)&c);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *c = (litryn_page_line_boxes){.allocator = a, .references = 1, .count = n};
    *chunk = c;
    *boxes = c->boxes;
    return LITRYN_OK;
}

void litryn_page_line_boxes_number(const litryn_page_line_boxes *c, litryn_u64 number)
{
    ((litryn_page_line_boxes *)(void *)c)->number = number;
}

litryn_u64 litryn_page_line_boxes_id(const litryn_page_line_boxes *c)
{
    return c->number;
}

size_t litryn_line_run_place(const litryn_line_run *r)
{
    return (size_t)(r->boxes - r->chunk->boxes);
}

void litryn_page_line_boxes_hold(const litryn_page_line_boxes *c)
{
    /* Only the count, and its runs at their first asking, change once others hold a chunk. */
    if (c)
    {
        ++((litryn_page_line_boxes *)(void *)c)->references;
    }
}

void litryn_page_line_boxes_drop(const litryn_page_line_boxes *c)
{
    if (c)
    {
        litryn_page_line_boxes *m = (litryn_page_line_boxes *)(void *)c;
        if (!--m->references)
        {
            litryn_deallocate(m->allocator, m, chunk_bytes(m->count),
                              _Alignof(litryn_page_line_boxes));
        }
    }
}

size_t litryn_page_line_boxes_runs(const litryn_page_line_boxes *c)
{
    if (!c->run_count)
    {
        litryn_page_line_boxes *m = (litryn_page_line_boxes *)(void *)c;
        litryn_u32 *ends = run_ends(c);
        m->valid = true;
        for (size_t i = 0; i < c->count; ++i)
        {
            const litryn_line_box *b = &c->boxes[i];
            m->valid = m->valid && b->left < b->right && b->top < b->bottom;
            /* Orders are modular: one follows another across the page's base too. */
            if (i &&
                (b->page != b[-1].page || b->frame != b[-1].frame || b->order != b[-1].order + 1))
            {
                ends[m->run_count++] = (litryn_u32)i;
            }
        }
        ends[m->run_count++] = (litryn_u32)c->count;
    }
    return c->run_count;
}

litryn_line_run litryn_page_line_boxes_run(const litryn_page_line_boxes *c, size_t k)
{
    const litryn_u32 *ends = run_ends(c);
    const size_t first = k ? ends[k - 1] : 0;
    return (litryn_line_run){.chunk = c,
                             .boxes = c->boxes + first,
                             .first = first,
                             .count = ends[k] - first,
                             .order = c->boxes[first].order,
                             .frame = c->boxes[first].frame,
                             .flow = c->boxes[first].page};
}

bool litryn_page_lines_same_boxes(const litryn_page_lines *a, size_t i, const litryn_page_lines *b,
                                  size_t j, size_t n)
{
    if (i > a->count || n > a->count - i || j > b->count || n > b->count - j)
    {
        return false;
    }
    while (n)
    {
        const litryn_line_run *x = litryn_page_lines_run(a, i);
        const litryn_line_run *y = litryn_page_lines_run(b, j);
        const size_t at = i - x->first;
        const size_t to = j - y->first;
        if (x->boxes + at != y->boxes + to)
        {
            return false;
        }
        size_t both = x->count - at < y->count - to ? x->count - at : y->count - to;
        both = both < n ? both : n;
        i += both;
        j += both;
        n -= both;
    }
    return true;
}

/* Of `count` pages the entry that holds line `line`: they are in line order, each from its
 * first_line, an empty one starting where the next does. */
static const litryn_page_lines *page_of_line(const litryn_page_lines *e, size_t count, size_t line,
                                             size_t *hint, size_t *walked)
{
    size_t p = *hint < count ? *hint : 0;
    size_t read = 0;
    const litryn_page_lines *found = NULL;
    for (size_t step = 0; step < 4 && p < count; ++step, ++p)
    {
        if (line >= e[p].first_line && line - e[p].first_line < e[p].count)
        {
            found = &e[p];
            break;
        }
        ++read;
        if (line < e[p].first_line)
        {
            break;
        }
    }
    if (!found)
    {
        /* The last page starting at or before the line. */
        size_t lo = 0;
        size_t hi = count;
        while (hi - lo > 1)
        {
            const size_t mid = lo + (hi - lo) / 2;
            ++read;
            if (e[mid].first_line <= line)
            {
                lo = mid;
            }
            else
            {
                hi = mid;
            }
        }
        p = lo;
        found = &e[lo];
    }
    *hint = p;
    if (walked)
    {
        *walked += read;
    }
    return found;
}

litryn_line_box litryn_page_rows_box(const litryn_page_rows *r, size_t line, size_t *hint,
                                     size_t *walked)
{
    const litryn_page_lines *e = page_of_line(r->pages, r->page_count, line, hint, walked);
    return line - e->first_line < e->count
               ? litryn_page_lines_box(e, *hint, line - e->first_line)
               : (litryn_line_box){.page = SIZE_MAX, .order = SIZE_MAX, .frame = SIZE_MAX};
}

litryn_result litryn_page_rows_create(litryn_allocator a, size_t pages, size_t runs,
                                      litryn_page_rows **out)
{
    if (!out || pages > SIZE_MAX / 2 / sizeof(litryn_page_lines) ||
        runs > SIZE_MAX / 2 / sizeof(litryn_line_run))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_page_rows *r = NULL;
    litryn_result s = litryn_allocate(a, sizeof(*r), _Alignof(litryn_page_rows), (void **)&r);
    if (s != LITRYN_OK)
    {
        return s;
    }
    *r = (litryn_page_rows){
        .allocator = a, .references = 1, .storage = sizeof(*r) + pages * sizeof(*r->pages)};
    if (pages)
    {
        s = litryn_allocate(a, pages * sizeof(*r->pages), _Alignof(litryn_page_lines),
                            (void **)&r->pages);
    }
    if (s == LITRYN_OK)
    {
        r->page_count = pages;
        s = runs ? litryn_allocate(a, runs * sizeof(*r->runs), _Alignof(litryn_line_run),
                                   (void **)&r->runs)
                 : LITRYN_OK;
    }
    if (s != LITRYN_OK)
    {
        litryn_page_rows_drop(r);
        return s;
    }
    r->run_capacity = runs;
    for (size_t p = 0; p < pages; ++p)
    {
        r->pages[p] = (litryn_page_lines){.runs = r->runs};
    }
    *out = r;
    return LITRYN_OK;
}

litryn_result litryn_page_rows_add(litryn_page_rows *r, size_t page, const litryn_line_run *run,
                                   size_t text, size_t order, size_t frame)
{
    const litryn_page_line_boxes *chunk = run->chunk;
    if (page >= r->page_count || page + 1 < r->filled || r->run_count == r->run_capacity ||
        !run->count || !chunk || !litryn_page_line_boxes_runs(chunk) || !chunk->valid)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (run->count > SIZE_MAX - r->line_count)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_page_lines *e = &r->pages[page];
    if (!e->run_count)
    {
        e->runs = r->runs + r->run_count;
        e->first_line = r->line_count;
    }
    r->runs[r->run_count++] = (litryn_line_run){.chunk = chunk,
                                                .boxes = run->boxes,
                                                .first = e->count,
                                                .count = run->count,
                                                .order = order,
                                                .frame = frame,
                                                .text = text,
                                                .flow = run->flow};
    ++e->run_count;
    e->count += run->count;
    r->filled = page + 1;
    r->line_count += run->count;
    r->held += run->count;
    r->storage += sizeof(*run) + run->count * sizeof(litryn_line_box);
    litryn_page_line_boxes_hold(chunk);
    return LITRYN_OK;
}

litryn_result litryn_page_rows_pass(litryn_page_rows *r, size_t page, size_t count)
{
    if (page >= r->page_count || page < r->filled)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (count > SIZE_MAX - r->line_count)
    {
        return LITRYN_ERROR_LIMIT;
    }
    r->filled = page + 1;
    r->line_count += count;
    return LITRYN_OK;
}

/* Takes orders [first, first + count) of the `lines` that `taken` holds a bit each of: false when
 * one is past them or taken already. */
static bool take_orders(litryn_u64 *taken, size_t lines, size_t first, size_t count)
{
    if (first >= lines || count > lines - first)
    {
        return false;
    }
    while (count)
    {
        const size_t at = first % 64;
        const size_t n = count < 64 - at ? count : 64 - at;
        const litryn_u64 bits = (n == 64 ? ~(litryn_u64)0 : ((litryn_u64)1 << n) - 1) << at;
        litryn_u64 *word = &taken[first / 64];
        if (*word & bits)
        {
            return false;
        }
        *word |= bits;
        first += n;
        count -= n;
    }
    return true;
}

litryn_result litryn_page_rows_end(litryn_page_rows *r)
{
    /* A page of no line stands where the next one's start, or the last one's end. */
    size_t next = r->line_count;
    for (size_t p = r->page_count; p--;)
    {
        litryn_page_lines *e = &r->pages[p];
        if (!e->count)
        {
            e->first_line = next;
            e->runs = p + 1 < r->page_count ? r->pages[p + 1].runs
                      : r->runs             ? r->runs + r->run_count
                                            : NULL;
        }
        next = e->first_line;
    }
    if (!r->held)
    {
        return LITRYN_OK;
    }
    const size_t bytes = (r->held - 1) / 64 * sizeof(litryn_u64) + sizeof(litryn_u64);
    litryn_u64 *taken = NULL;
    const litryn_result s =
        litryn_allocate(r->allocator, bytes, _Alignof(litryn_u64), (void **)&taken);
    if (s != LITRYN_OK)
    {
        return s;
    }
    memset(taken, 0, bytes);
    bool once = true;
    for (size_t k = 0; once && k < r->run_count; ++k)
    {
        once = take_orders(taken, r->held, r->runs[k].order, r->runs[k].count);
    }
    litryn_deallocate(r->allocator, taken, bytes, _Alignof(litryn_u64));
    return once ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* boxes[0, n), page p's lines, as a chunk, each made relative to the least order and frame among
 * them, its runs the page's. */
static litryn_result add_boxes(litryn_page_rows *r, size_t p, const litryn_line_box *boxes,
                               size_t n)
{
    size_t order = SIZE_MAX;
    size_t frame = SIZE_MAX;
    for (size_t i = 0; i < n; ++i)
    {
        order = boxes[i].order < order ? boxes[i].order : order;
        frame = boxes[i].frame < frame ? boxes[i].frame : frame;
    }
    const litryn_page_line_boxes *chunk = NULL;
    litryn_line_box *made = NULL;
    litryn_result s = litryn_page_line_boxes_create(r->allocator, n, &chunk, &made);
    if (s != LITRYN_OK)
    {
        return s;
    }
    for (size_t i = 0; i < n; ++i)
    {
        made[i] = boxes[i];
        made[i].page = 0;
        made[i].order -= order;
        made[i].frame -= frame;
    }
    const size_t runs = litryn_page_line_boxes_runs(chunk);
    for (size_t k = 0; s == LITRYN_OK && k < runs; ++k)
    {
        const litryn_line_run run = litryn_page_line_boxes_run(chunk, k);
        s = litryn_page_rows_add(r, p, &run, 0, order + run.order, frame + run.frame);
    }
    litryn_page_line_boxes_drop(chunk);
    return s;
}

litryn_result litryn_page_rows_make(litryn_allocator a, const litryn_line_box *boxes, size_t count,
                                    size_t pages, litryn_page_rows **out)
{
    if (!out || (count && !boxes))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t runs = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_line_box *b = &boxes[i];
        if (b->page >= pages || (i && b->page < b[-1].page))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        runs +=
            !i || b->page != b[-1].page || b->frame != b[-1].frame || b->order != b[-1].order + 1;
    }
    litryn_page_rows *r = NULL;
    litryn_result s = litryn_page_rows_create(a, pages, runs, &r);
    for (size_t i = 0; s == LITRYN_OK && i < count;)
    {
        size_t end = i + 1;
        while (end < count && boxes[end].page == boxes[i].page)
        {
            ++end;
        }
        s = add_boxes(r, boxes[i].page, boxes + i, end - i);
        i = end;
    }
    s = s == LITRYN_OK ? litryn_page_rows_end(r) : s;
    if (s != LITRYN_OK)
    {
        litryn_page_rows_drop(r);
        return s;
    }
    *out = r;
    return LITRYN_OK;
}

void litryn_page_rows_hold(const litryn_page_rows *r)
{
    /* Only the count changes after rows are made. */
    ++((litryn_page_rows *)(void *)r)->references;
}

void litryn_page_rows_drop(const litryn_page_rows *rows)
{
    litryn_page_rows *r = (litryn_page_rows *)(void *)rows;
    if (!r || --r->references)
    {
        return;
    }
    for (size_t k = 0; k < r->run_count; ++k)
    {
        litryn_page_line_boxes_drop(r->runs[k].chunk);
    }
    litryn_deallocate(r->allocator, r->runs, r->run_capacity * sizeof(*r->runs),
                      _Alignof(litryn_line_run));
    litryn_deallocate(r->allocator, r->pages, r->page_count * sizeof(*r->pages),
                      _Alignof(litryn_page_lines));
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_page_rows));
}
