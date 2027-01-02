#include "test.h"
/* How the editing index puts things in order (native_edit_order.h) against a reference. The merge
 * sort: runs that interleave in long blocks, as a footnoted page's text and notes do, and in single
 * elements, random runs, a one-element tail. The order by target: texts with empty lines, notes,
 * text given to a command, formulas broken over lines and pages, lines painted from their end or
 * with a cell of an earlier target after the others, and cells of no order at all, cut into
 * segments anywhere. All: every allocation failure. */
#include "native_edit_order.h"
#include <string.h>

static bool value_before(const void *context, const void *x, const void *y)
{
    (void)context;
    return *(const size_t *)x < *(const size_t *)y;
}

static bool small_before(const void *context, const void *x, const void *y)
{
    (void)context;
    return *(const litryn_u32 *)x < *(const litryn_u32 *)y;
}

static size_t next(litryn_u64 *state)
{
    *state ^= *state << 13;
    *state ^= *state >> 7;
    *state ^= *state << 17;
    return (size_t)(*state >> 11);
}

/* The values 0 .. n - 1 in `v`, in the arrangement `kind` makes. */
static void arrange(size_t *v, size_t n, unsigned kind, litryn_u64 *state)
{
    size_t o = 0;
    if (kind == 0) /* Descending: every run one element. */
    {
        for (size_t i = 0; i < n; ++i)
            v[i] = n - 1 - i;
        return;
    }
    if (kind == 1) /* Pages of text then notes: each page's text, then its notes, in order. */
    {
        const size_t half = n / 2;
        const size_t page = 1 + next(state) % 40;
        for (size_t p = 0; p * page < half || p * page < n - half; ++p)
        {
            for (size_t i = p * page; i < (p + 1) * page && i < half; ++i)
                v[o++] = i;
            for (size_t i = p * page; i < (p + 1) * page && half + i < n; ++i)
                v[o++] = half + i;
        }
        return;
    }
    if (kind == 2) /* Sorted but for a one-element tail before them all. */
    {
        for (size_t i = 0; i + 1 < n; ++i)
            v[i] = i + 1;
        if (n)
            v[n - 1] = 0;
        return;
    }
    if (kind == 3) /* Sorted. */
    {
        for (size_t i = 0; i < n; ++i)
            v[i] = i;
        return;
    }
    /* Random runs: each value dealt to one of a few runs, the runs set one after another. */
    const size_t runs = 1 + next(state) % 9;
    for (size_t r = 0; r < runs; ++r)
    {
        litryn_u64 deal = *state;
        for (size_t i = 0; i < n; ++i)
        {
            if (next(&deal) % runs == r)
                v[o++] = i;
        }
    }
    *state = *state * 6364136223846793005u + 1;
}

static int run_sort(void)
{
    static size_t values[4096], copy[4096];
    static litryn_u32 small[4096];
    litryn_u64 state = 0x9e3779b97f4a7c15u;
    test_allocator_state memory = {0};
    for (size_t round = 0; round < 400; ++round)
    {
        const size_t n = round < 8 ? round : 1 + next(&state) % 4096;
        const unsigned kind = (unsigned)(round % 5);
        arrange(values, n, kind, &state);
        for (size_t i = 0; i < n; ++i)
            small[i] = (litryn_u32)values[i];
        memcpy(copy, values, n * sizeof(*values));
        CHECK(litryn_edit_run_sort(test_allocator_make(&memory), values, n, sizeof(*values),
                                   _Alignof(size_t), value_before, NULL) == LITRYN_OK);
        CHECK(litryn_edit_run_sort(test_allocator_make(&memory), small, n, sizeof(*small),
                                   _Alignof(litryn_u32), small_before, NULL) == LITRYN_OK);
        for (size_t i = 0; i < n; ++i)
            CHECK(values[i] == i && small[i] == i);
        CHECK(!memory.live_count && !memory.metadata_error);
        if (round % 50 == 7)
        {
            /* Each allocation failing leaves the values as they were and nothing behind. */
            for (size_t fail = 1; fail <= 2; ++fail)
            {
                memcpy(values, copy, n * sizeof(*values));
                memory.fail_on_attempt = memory.attempts + fail;
                const litryn_result r =
                    litryn_edit_run_sort(test_allocator_make(&memory), values, n, sizeof(*values),
                                         _Alignof(size_t), value_before, NULL);
                memory.fail_on_attempt = 0;
                CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY || r == LITRYN_OK);
                if (r != LITRYN_OK)
                    CHECK(!memcmp(values, copy, n * sizeof(*values)));
                CHECK(!memory.live_count && !memory.metadata_error);
            }
        }
    }
    puts("PASS run sort: interleaved blocks, single-element runs, random runs, a one-element tail "
         "and sorted input as a reference sorts them; allocation failures leave the input");
    return 0;
}

enum
{
    CELLS_MOST = 600
};

/* Cells in the order they are painted in, and the segments they are cut into. */
typedef struct painted
{
    litryn_native_edit_cell cells[CELLS_MOST];
    size_t count;
    litryn_native_edit_chunk_cell packed[CELLS_MOST];
    litryn_u32 places[CELLS_MOST];               /* The cell at each place of a segment, */
    size_t placed[CELLS_MOST];                   /* and each cell's place. */
    litryn_native_edit_chunk chunks[CELLS_MOST]; /* One for each segment. */
    litryn_native_edit_segment segments[CELLS_MOST];
    size_t segment_count;
    litryn_edit_run runs[CELLS_MOST];
    size_t run_count;
} painted;

static void paint(painted *p, litryn_native_edit_cell c)
{
    if (p->count < CELLS_MOST)
    {
        p->cells[p->count++] = c;
    }
}

/* Pages of a text: paragraphs of one or two targets, each line of a few cells, and between them
 * empty lines, whose targets come after all of the text's. Some paragraphs hold words given to a
 * command, a group before the text's own; some a formula whose pieces on earlier lines are painted
 * before it; the pages end in their notes, whose places come after all of the text. */
static void paint_text(painted *p, litryn_u64 *state)
{
    const size_t kind = next(state) % 8;
    const size_t paragraphs = 1 + next(state) % 60;
    const size_t notes_from = 4 * paragraphs;
    const size_t blanks_from = 8 * paragraphs;
    const size_t own = 5;
    size_t start = 0, note_start = 100000, line = 0, blanks = 0, notes = 0;
    size_t page_paragraphs = 1 + next(state) % 9;
    for (size_t i = 0; i < paragraphs; ++i)
    {
        const size_t target = 2 * i;
        const bool command = kind & 1 && next(state) % 4 == 0;
        for (size_t c = 1 + next(state) % 5; c; --c)
        {
            litryn_native_edit_cell cell = {.kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                            .target = target + (c == 1),
                                            .navigation_group = command ? i % own : own,
                                            .start = start,
                                            .length = (litryn_u32)(1 + next(state) % 3),
                                            .line = (litryn_u32)line};
            const size_t earlier = kind & 2 ? next(state) % 9 : 0;
            for (size_t k = 0; k + 6 < earlier; ++k)
            {
                cell.continuation = true;
                paint(p, cell);
                cell.line = (litryn_u32)++line;
            }
            cell.continuation = false;
            paint(p, cell);
            start += cell.length;
            line += next(state) % 3 == 0;
        }
        ++line;
        if (kind & 4 && next(state) % 5 == 0)
        {
            paint(p, (litryn_native_edit_cell){.kind = LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH,
                                               .target = blanks_from + blanks++,
                                               .navigation_group = own,
                                               .start = start,
                                               .line = (litryn_u32)line++});
        }
        if (!--page_paragraphs || i + 1 == paragraphs)
        {
            page_paragraphs = 1 + next(state) % 9;
            for (size_t n = next(state) % 4; n; --n)
            {
                paint(p, (litryn_native_edit_cell){.kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                                   .target = notes_from + notes++,
                                                   .navigation_group = own,
                                                   .start = note_start,
                                                   .length = 2,
                                                   .line = (litryn_u32)line++});
                note_start += 2;
            }
        }
    }
}

/* Some of the lines painted in another order than the text's: from their end, or their first cell
 * after the others. */
static void turn_lines(painted *p, litryn_u64 *state)
{
    for (size_t first = 0, end; first < p->count; first = end)
    {
        for (end = first + 1; end < p->count && p->cells[end].line == p->cells[first].line; ++end)
        {
        }
        const size_t kind = next(state) % 4;
        for (size_t i = first, k = end - 1; kind == 1 && i < k; ++i, --k)
        {
            const litryn_native_edit_cell c = p->cells[i];
            p->cells[i] = p->cells[k];
            p->cells[k] = c;
        }
        const litryn_native_edit_cell c = p->cells[first];
        for (size_t i = first; kind == 2 && i < end; ++i)
        {
            p->cells[i] = i + 1 < end ? p->cells[i + 1] : c;
        }
    }
}

/* Cells whose numbers follow no rule. */
static void paint_any(painted *p, litryn_u64 *state)
{
    static const litryn_native_edit_cell_kind kinds[] = {
        LITRYN_NATIVE_EDIT_TEXT_CLUSTER, LITRYN_NATIVE_EDIT_SOURCE_BREAK,
        LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH, LITRYN_NATIVE_EDIT_VACANT_GAP,
        LITRYN_NATIVE_EDIT_HARDLINE};
    const size_t targets = 1 + next(state) % 9;
    const size_t groups = 1 + next(state) % 4;
    for (size_t n = next(state) % 90; n; --n)
    {
        litryn_native_edit_cell cell = {.kind = kinds[next(state) % 5]};
        cell.target = next(state) % targets;
        cell.navigation_group = next(state) % groups;
        cell.start = next(state) % 30;
        cell.length = (litryn_u32)(next(state) % 4);
        cell.line = (litryn_u32)(next(state) % 7);
        cell.continuation = next(state) % 6 == 0;
        paint(p, cell);
    }
}

/* The places of the cells of segment s, each line's in the order by target: none where they are
 * painted in it, and nothing left behind by an allocation that fails. */
static void place(painted *p, const litryn_native_edit_segment *s, bool fail)
{
    test_allocator_state memory = {0};
    const litryn_native_edit_cell *const cells = &p->cells[s->first_cell];
    litryn_u32 *found = NULL;
    CHECK(litryn_edit_places(test_allocator_make(&memory), cells, s->count, &found) == LITRYN_OK);
    bool follow = true;
    for (size_t i = 1; i < s->count; ++i)
    {
        follow = follow && (cells[i].line != cells[i - 1].line ||
                            litryn_edit_follows(&cells[i - 1], &cells[i]));
    }
    CHECK(!found == follow);
    for (size_t i = 0; i < s->count; ++i)
    {
        const litryn_u32 cell = found ? found[i] : (litryn_u32)i;
        CHECK(cell < s->count && cells[cell].line == cells[i].line);
        p->places[s->first_cell + i] = cell;
        p->placed[s->first_cell + cell] = i;
    }
    p->chunks[p->segment_count].places = found ? &p->places[s->first_cell] : NULL;
    const size_t attempts = memory.attempts;
    litryn_deallocate(test_allocator_make(&memory), found, s->count * sizeof(*found),
                      _Alignof(litryn_u32));
    for (size_t k = 1; fail && k <= attempts; ++k)
    {
        memory.fail_on_attempt = memory.attempts + k;
        CHECK(litryn_edit_places(test_allocator_make(&memory), cells, s->count, &found) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              !found);
        memory.fail_on_attempt = 0;
    }
    CHECK(!memory.live_count && !memory.metadata_error);
}

/* Cuts the cells into segments of up to `most`, their numbers relative to the segment's smallest,
 * and each segment into its runs. */
static void cut(painted *p, size_t most, bool fail, litryn_u64 *state)
{
    p->segment_count = p->run_count = 0;
    for (size_t first = 0; first < p->count;)
    {
        size_t end = first + 1 + next(state) % most;
        end = end < p->count ? end : p->count;
        p->chunks[p->segment_count] =
            (litryn_native_edit_chunk){.count = end - first, .cells = &p->packed[first]};
        litryn_native_edit_segment s = {.chunk = &p->chunks[p->segment_count],
                                        .count = end - first,
                                        .first_cell = first,
                                        .target = SIZE_MAX,
                                        .line = SIZE_MAX,
                                        .start = SIZE_MAX,
                                        .navigation_group = SIZE_MAX};
        for (size_t i = first; i < end; ++i)
        {
            const litryn_native_edit_cell *const c = &p->cells[i];
            s.target = c->target < s.target ? c->target : s.target;
            s.line = c->line < s.line ? c->line : s.line;
            s.start = c->start < s.start ? c->start : s.start;
            s.navigation_group =
                c->navigation_group < s.navigation_group ? c->navigation_group : s.navigation_group;
        }
        for (size_t i = first; i < end; ++i)
        {
            const litryn_native_edit_cell *const c = &p->cells[i];
            p->packed[i] = (litryn_native_edit_chunk_cell){
                .kind = (unsigned char)c->kind,
                .target = (litryn_u32)(c->target - s.target),
                .line = (litryn_u32)(c->line - s.line),
                .start = (litryn_u32)(c->start - s.start),
                .length = c->length,
                .navigation_group = (litryn_u32)(c->navigation_group - s.navigation_group),
                .flags = c->continuation ? LITRYN_NATIVE_EDIT_CONTINUATION : 0};
        }
        place(p, &s, fail);
        for (size_t i = 0; i < s.count; ++i)
        {
            if (!i || !litryn_edit_follows(&p->cells[first + p->places[first + i - 1]],
                                           &p->cells[first + p->places[first + i]]))
            {
                p->runs[p->run_count++] = (litryn_edit_run){p->segment_count, i, s.count};
            }
            p->runs[p->run_count - 1].end = i + 1;
        }
        p->segments[p->segment_count++] = s;
        first = end;
    }
}

/* What the reference orders cells by, the most significant first; the last is their number. */
typedef struct placed
{
    size_t key[5];
} placed;

static placed place_of(const painted *p, size_t i)
{
    const litryn_native_edit_cell *const c = &p->cells[i];
    return (placed){{c->target, c->start, c->length != 0, c->continuation, i}};
}

static int placed_compare(const void *x, const void *y)
{
    const placed *const a = x;
    const placed *const b = y;
    for (size_t i = 0; i < 5; ++i)
    {
        if (a->key[i] != b->key[i])
        {
            return a->key[i] < b->key[i] ? -1 : 1;
        }
    }
    return 0;
}

static size_t segment_of(const painted *p, size_t cell)
{
    size_t k = 0;
    while (cell >= p->segments[k].first_cell + p->segments[k].count)
    {
        ++k;
    }
    return k;
}

/* How many stretches of cells at places in turn, each of one segment, the order is in: one a piece.
 */
static size_t stretches(const painted *p, const placed *order)
{
    size_t count = 0;
    for (size_t i = 0; i < p->count; ++i)
    {
        const size_t cell = order[i].key[4];
        const size_t last = i ? order[i - 1].key[4] : 0;
        count += !i || p->placed[last] + 1 != p->placed[cell] ||
                 segment_of(p, cell) != segment_of(p, last);
    }
    return count;
}

/* Whether each target's cells follow one another clear in the order, a broken formula's pieces
 * aside. */
static bool reference_clear(const painted *p, const placed *order)
{
    const litryn_native_edit_cell *last = NULL;
    for (size_t i = 0; i < p->count; ++i)
    {
        const litryn_native_edit_cell *const c = &p->cells[order[i].key[4]];
        if (c->continuation)
        {
            continue;
        }
        if (last && last->target == c->target &&
            (last->kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH ||
             last->kind == LITRYN_NATIVE_EDIT_VACANT_GAP ||
             c->kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH ||
             c->kind == LITRYN_NATIVE_EDIT_VACANT_GAP ||
             last->navigation_group != c->navigation_group ||
             last->start + last->length > c->start))
        {
            return false;
        }
        last = c;
    }
    return true;
}

/* The order of the cells: each position's cell, read in turn, from the last and anywhere, each
 * target's first place and the number of pieces. */
static void order_holds(const painted *p, const litryn_edit_order *o, litryn_u64 *state)
{
    static placed order[CELLS_MOST];
    for (size_t i = 0; i < p->count; ++i)
    {
        order[i] = place_of(p, i);
    }
    qsort(order, p->count, sizeof(*order), placed_compare);
    const size_t parts = stretches(p, order);
    /* Without pieces the order is the one the cells are painted in: no segment but the last ends
     * before its cells do. */
    CHECK(o->pieces.length ? o->pieces.length == parts + 1 : parts <= p->segment_count);
    size_t near = 0, back = 0, any = 0;
    for (size_t i = 0; i < p->count; ++i)
    {
        const size_t cell = order[i].key[4];
        if (!o->pieces.length)
        {
            CHECK(cell == i);
            continue;
        }
        const size_t last = p->count - 1 - i;
        const size_t other = next(state) % p->count;
        CHECK(litryn_edit_order_cell(o, p->segments, i, NULL) == cell &&
              litryn_edit_order_cell(o, p->segments, i, &near) == cell &&
              litryn_edit_order_cell(o, p->segments, last, &back) == order[last].key[4] &&
              litryn_edit_order_cell(o, p->segments, other, &any) == order[other].key[4]);
    }
    const size_t most = p->count ? order[p->count - 1].key[0] : 0;
    for (size_t t = 0, i = 0; t <= most + 1; ++t)
    {
        while (i < p->count && order[i].key[0] < t)
        {
            ++i;
        }
        CHECK(litryn_edit_order_target(o, p->segments, p->segment_count, t, p->count) == i);
    }
    bool clear = litryn_edit_order_clear(o, p->segments, p->segment_count);
    for (size_t k = 0; k < p->segment_count; ++k)
    {
        const litryn_native_edit_segment *const s = &p->segments[k];
        clear =
            litryn_edit_cells_clear(&p->cells[s->first_cell], s->chunk->places, s->count) && clear;
    }
    CHECK(clear == reference_clear(p, order));
}

static int order_by_target(void)
{
    static painted p;
    litryn_u64 state = 0x2545f4914f6cdd1du;
    test_allocator_state memory = {0};
    size_t own = 0, clear = 0;

    enum
    {
        ROUNDS = 4000
    };

    for (size_t round = 0; round < ROUNDS; ++round)
    {
        p.count = 0;
        if (round % 4 == 3)
        {
            paint_any(&p, &state);
        }
        else
        {
            paint_text(&p, &state);
            if (round % 5 == 1)
            {
                turn_lines(&p, &state);
            }
            if (round % 16 == 0 && p.count)
            {
                /* One cell of a text that stands anywhere. */
                litryn_native_edit_cell *const c = &p.cells[next(&state) % p.count];
                c->start = next(&state) % 200;
                c->target = next(&state) % 60;
            }
        }
        cut(&p, round % 3 ? 90 : 4, round % 50 == 1, &state);
        litryn_edit_order o = {0};
        const size_t before = memory.attempts;
        CHECK(litryn_edit_order_make(test_allocator_make(&memory), p.segments, p.runs, p.run_count,
                                     &o) == LITRYN_OK);
        const size_t attempts = memory.attempts - before;
        order_holds(&p, &o, &state);
        own += !o.pieces.length;
        clear += litryn_edit_order_clear(&o, p.segments, p.segment_count);
        litryn_vector_destroy(&o.pieces);
        CHECK(!memory.live_count && !memory.metadata_error);
        for (size_t fail = 1; round % 50 == 1 && fail <= attempts; ++fail)
        {
            litryn_edit_order none = {0};
            memory.fail_on_attempt = memory.attempts + fail;
            CHECK(litryn_edit_order_make(test_allocator_make(&memory), p.segments, p.runs,
                                         p.run_count, &none) == LITRYN_ERROR_OUT_OF_MEMORY);
            memory.fail_on_attempt = 0;
            CHECK(!none.pieces.length && !memory.live_count && !memory.metadata_error);
        }
    }
    /* Neither the cells' own order nor another is all there was. */
    CHECK(own > ROUNDS / 50 && own < ROUNDS / 2 && clear > ROUNDS / 2 && clear < ROUNDS);
    puts(
        "PASS the order by target: as a reference sorts the cells, one piece a stretch, none where "
        "they stand in the order already; each target's cells clear of each other or not; "
        "allocation failures leave nothing behind");
    return 0;
}

int main(void)
{
    return run_sort() || order_by_target();
}
