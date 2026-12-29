#include "native_pointer.h"
#include "test_native_highlight.h"
#include "test_page_boxes.h"
#ifndef LITRYN_TEST_NATIVE_CROSS_RANGE_H
#define LITRYN_TEST_NATIVE_CROSS_RANGE_H

/* The highlight of everything between the first and the last stop of a text, on a page in its
 * middle: each line one patch out of its chunk's table, in the same visits however many letters
 * its lines have, and with no allocation of the index's. More pages cost the search for this one
 * alone, a visit for each time their number doubles. */
static int highlight_locality(void)
{
    enum
    {
        LINES = 8
    };

    static const size_t sizes[][2] = {{1, 2}, {1, 16}, {32, 16}, {1024, 2}}; /* pages, letters */
    size_t visits = 0;
    for (size_t row = 0; row < sizeof(sizes) / sizeof(sizes[0]); ++row)
    {
        const size_t pages = sizes[row][0];
        const size_t letters = sizes[row][1];
        const size_t n = pages * LINES * letters;
        size_t doublings = 0;
        for (size_t p = pages; p > 1; p /= 2)
        {
            ++doublings;
        }
        test_allocator_state memory = {0};
        const litryn_allocator allocator = test_allocator_make(&memory);
        litryn_native_edit_cell *cells = NULL;
        litryn_page_box *boxes = NULL;
        CHECK(litryn_allocate(allocator, n * sizeof(*cells), _Alignof(litryn_native_edit_cell),
                              (void **)&cells) == LITRYN_OK);
        CHECK(litryn_allocate(allocator, pages * sizeof(*boxes), _Alignof(litryn_page_box),
                              (void **)&boxes) == LITRYN_OK);
        test_page_boxes(boxes, pages);
        for (size_t i = 0; i < n; ++i)
        {
            const size_t line = i / letters;
            const litryn_i64 left = (litryn_i64)(i % letters) * 5;
            const litryn_i64 top = (litryn_i64)(line % LINES) * 10;
            cells[i] = (litryn_native_edit_cell){.target = line / 3,
                                                 .page = (litryn_u32)(line / LINES),
                                                 .line = (litryn_u32)line,
                                                 .cluster = i,
                                                 .start = i,
                                                 .length = 1,
                                                 .left = left,
                                                 .right = left + 5,
                                                 .top = top,
                                                 .bottom = top + 10,
                                                 .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER};
        }
        const litryn_inspection_identity id = {1, 2, 3, 4, 5, 6};
        const litryn_native_edit_descriptors d = {id,    (pages * LINES + 2) / 3,
                                                  pages, pages * LINES,
                                                  n,     cells,
                                                  n,     boxes,
                                                  false, NULL,
                                                  NULL,  NULL};
        const litryn_native_edit_limits limits = {n,        n * 2, n, 64000000, 100000, 64000000,
                                                  SIZE_MAX, 1,     1, true,     true};
        litryn_native_edit *owner = NULL;
        CHECK(litryn_native_edit_create(allocator, &d, limits, &owner) == LITRYN_OK);
        const size_t before = memory.attempts;
        litryn_vector patches = test_patches();
        size_t work = 0;
        CHECK(litryn_native_edit_range_stands(owner, id, 2 * n - 1, 0, &work) == LITRYN_OK);
        for (size_t page = pages / 2; page < pages && page <= pages / 2 + 1; ++page)
        {
            CHECK(litryn_native_edit_highlight(owner, id, 2 * n - 1, 0, page, &patches, &work) ==
                      LITRYN_OK &&
                  patches.length == LINES);
            for (size_t i = 0; i < LINES; ++i)
            {
                const litryn_native_edit_patch *const p =
                    (const litryn_native_edit_patch *)patches.data + i;
                CHECK(!p->bent && p->corners[0] == 0 && p->corners[1] == (litryn_i64)i * 10 &&
                      p->corners[4] == (litryn_i64)letters * 5 &&
                      p->corners[5] == (litryn_i64)i * 10 + 10);
            }
            visits = visits ? visits : work;
            CHECK(work >= visits && work <= visits + doublings);
        }
        CHECK(memory.attempts == before);
        printf("highlight locality pages=%zu letters=%zu visits=%zu patches=%zu\n", pages, n, work,
               patches.length);
        litryn_vector_destroy(&patches);
        litryn_native_edit_destroy(owner);
        litryn_deallocate(allocator, boxes, pages * sizeof(*boxes), _Alignof(litryn_page_box));
        litryn_deallocate(allocator, cells, n * sizeof(*cells), _Alignof(litryn_native_edit_cell));
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return 0;
}

static bool holds_no_text(const litryn_native_edit_cell *c)
{
    return c->kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH || c->kind == LITRYN_NATIVE_EDIT_HARDLINE;
}

/* Whether a range may stand between the stops a and b, by the cells alone. */
static bool range_expected(const litryn_native_edit_cell *cells, size_t count, size_t a, size_t b)
{
    const litryn_native_edit_cell *const c[2] = {&cells[a / 2], &cells[b / 2]};
    size_t at[2];
    bool after[2];
    for (unsigned side = 0; side < 2; ++side)
    {
        const bool right = (side ? b : a) % 2 != 0;
        if (!litryn_native_edit_has_stop(c[side], right))
        {
            return false;
        }
        after[side] = right != c[side]->rtl;
        at[side] = c[side]->start + (after[side] ? c[side]->length : 0);
    }
    const size_t lo = at[0] < at[1] ? at[0] : at[1];
    const size_t hi = at[0] < at[1] ? at[1] : at[0];
    const bool within = c[0]->target == c[1]->target;
    size_t held = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t from = cells[i].start;
        const size_t to = from + cells[i].length;
        if (within && cells[i].target == c[0]->target && from >= lo && to <= hi)
        {
            held += cells[i].length;
        }
        if (!within && cells[i].navigation_group == c[0]->navigation_group &&
            ((from < lo && lo < to) || (from < hi && hi < to)))
        {
            return false;
        }
    }
    return within ? held == hi - lo
                  : c[0]->navigation_group == c[1]->navigation_group &&
                        c[0]->kind != LITRYN_NATIVE_EDIT_VACANT_GAP &&
                        c[1]->kind != LITRYN_NATIVE_EDIT_VACANT_GAP &&
                        (holds_no_text(c[0]) || holds_no_text(c[1]) || lo != hi ||
                         (after[0] != after[1] && c[after[0] ? 1 : 0]->paragraph_start));
}

/* The cells that a highlight between the stops a and b of a range that stands holds, by the cells
 * alone: their places in the text and, of the empty lines at its two ends, their lines. */
static size_t held_expected(const litryn_native_edit_cell *cells, size_t count, size_t a, size_t b,
                            size_t *held)
{
    size_t at[2];
    size_t cell[2] = {a / 2, b / 2};
    for (unsigned side = 0; side < 2; ++side)
    {
        const litryn_native_edit_cell *const c = &cells[cell[side]];
        at[side] = c->start + (((side ? b : a) % 2 != 0) != c->rtl ? c->length : 0);
    }
    const bool back =
        at[0] > at[1] || (at[0] == at[1] && cells[cell[0]].line > cells[cell[1]].line);
    const size_t lo = at[back];
    const size_t hi = at[!back];
    const size_t first = cell[back];
    const size_t last_line = cells[cell[!back]].line;
    const bool within = cells[a / 2].target == cells[b / 2].target;
    size_t n = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_native_edit_cell *const c = &cells[i];
        const bool text = c->start < hi && c->start + c->length > lo;
        const bool empty = (c->start > lo || i == first || c->line > cells[first].line) &&
                           (c->start < hi || c->line < last_line) && c->start >= lo &&
                           c->start <= hi;
        if (!c->suppressed && c->kind != LITRYN_NATIVE_EDIT_VACANT_GAP &&
            (within ? c->target == cells[a / 2].target
                    : c->navigation_group == cells[a / 2].navigation_group) &&
            (holds_no_text(c) ? empty : text))
        {
            held[n++] = i;
        }
    }
    return n;
}

/* Ranges proved by their ends (litryn_native_edit_range_stands) in groups of texts with line breaks
 * and empty lines in them, empty paragraphs and gaps of random lengths, some one inside the end of
 * the one before, some with a letter missing between two cells: what the cells themselves say, and
 * between two targets in as many visits as two searches of the index take, however much lies
 * between. Their lines run right or left over pages of twelve, letters apart, touching or
 * overlapping, half of the indexes with two frames a page: the highlight of a range is what its
 * cells cover. */
static int ranges_stand(void)
{
    static const size_t sizes[] = {8, 64, 1024, 16384};
    const litryn_inspection_identity id = {1, 2, 3, 4, 5, 6};
    const litryn_allocator allocator = litryn_allocator_system();
    uint64_t seed = 20261226;
    size_t standing = 0, refused = 0, across = 0, painted = 0;
    for (size_t size = 0; size < 4; ++size)
    {
        const size_t n = sizes[size];
        litryn_native_edit_cell *cells = NULL;
        CHECK(litryn_allocate(allocator, n * sizeof(*cells), _Alignof(litryn_native_edit_cell),
                              (void **)&cells) == LITRYN_OK);
        size_t targets = 0, lines = 0, at = 0, group = 0, clusters = 0;
        bool leftwards = false;
        litryn_i64 x = 0;
        for (size_t i = 0; i < n; ++i)
        {
            seed = seed * 6364136223846793005u + 1442695040888963407u;
            const unsigned draw = (unsigned)(seed >> 40);
            const unsigned place = (unsigned)(seed >> 20);
            const litryn_native_edit_cell_kind before =
                i ? cells[i - 1].kind : LITRYN_NATIVE_EDIT_VACANT_GAP;
            /* A line break is told on the line it begins, before that line's text or its place. */
            const bool begun = before == LITRYN_NATIVE_EDIT_SOURCE_BREAK;
            const bool empty = before == LITRYN_NATIVE_EDIT_HARDLINE;
            const bool same =
                begun ||
                (draw % 3 && (before == LITRYN_NATIVE_EDIT_TEXT_CLUSTER || (empty && i + 1 < n)));
            const unsigned drawn = (draw >> 4) % 12;
            const litryn_native_edit_cell_kind kind =
                begun ? drawn % 2 ? LITRYN_NATIVE_EDIT_HARDLINE : LITRYN_NATIVE_EDIT_TEXT_CLUSTER
                : empty && same           ? LITRYN_NATIVE_EDIT_SOURCE_BREAK
                : !drawn && !same         ? LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH
                : drawn == 1 && !same     ? LITRYN_NATIVE_EDIT_VACANT_GAP
                : drawn == 2 && i + 1 < n ? LITRYN_NATIVE_EDIT_SOURCE_BREAK
                                          : LITRYN_NATIVE_EDIT_TEXT_CLUSTER;
            const bool text = kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER;
            const bool broken = kind == LITRYN_NATIVE_EDIT_SOURCE_BREAK;
            const bool inside = !same && at > 1 && (draw >> 8) % 16 == 0;
            const bool next = !i || (!begun && (!same || broken));
            targets += i && !same;
            lines += i && next;
            group += i && !same && (draw >> 12) % 256 == 0;
            at = at - (inside ? 1 : 0) + (!begun && (draw >> 8) % 16 == 1 ? 1 : 0);
            across += inside;
            leftwards = next ? text && place % 3 == 0 : leftwards;
            x = next ? leftwards ? 90 : 0 : x;
            const litryn_i64 width = text ? 1 + (litryn_i64)(place >> 4) % 9 : broken ? 0 : 100;
            const litryn_i64 apart = next || begun || place % 8 > 1 ? 0 : place % 8 ? 3 : -1;
            const litryn_i64 left = leftwards ? x - apart - width : x + apart;
            x = leftwards ? left : left + width;
            cells[i] = (litryn_native_edit_cell){
                .target = targets,
                .navigation_group = group,
                .page = (litryn_u32)(lines / 12),
                .line = (litryn_u32)lines,
                .cluster = text ? clusters : SIZE_MAX,
                .start = at,
                .length = text ? 1 + (draw >> 16) % 3 : broken,
                .left = left,
                .top = (litryn_i64)(lines % 12) * 10,
                .right = left + width,
                .bottom = (litryn_i64)(lines % 12) * 10 + 10,
                .kind = kind,
                .suppressed = broken,
                .rtl = text && (same && before == LITRYN_NATIVE_EDIT_TEXT_CLUSTER ? cells[i - 1].rtl
                                                                                  : drawn > 9),
                .paragraph_start = text && !same && (draw >> 20) % 2};
            clusters += text;
            at += cells[i].length;
        }
        const size_t pages = lines / 12 + 1;
        litryn_page_box *boxes = NULL;
        litryn_line_box *bands = NULL;
        size_t *held = NULL;
        CHECK(litryn_allocate(allocator, pages * sizeof(*boxes), _Alignof(litryn_page_box),
                              (void **)&boxes) == LITRYN_OK &&
              litryn_allocate(allocator, (lines + 1) * sizeof(*bands), _Alignof(litryn_line_box),
                              (void **)&bands) == LITRYN_OK &&
              litryn_allocate(allocator, n * sizeof(*held), _Alignof(size_t), (void **)&held) ==
                  LITRYN_OK);
        test_page_boxes(boxes, pages);
        for (size_t line = 0; line <= lines; ++line)
        {
            const litryn_i64 top = (litryn_i64)(line % 12) * 10;
            bands[line] = (litryn_line_box){0, top, 100, top + 10, line / 12, line, line / 3 % 2};
        }
        const bool framed = size % 2 != 0;
        const litryn_native_edit_descriptors d = {
            id,     targets + 1,           pages, lines + 1, clusters, cells, n, boxes,
            framed, framed ? bands : NULL, NULL,  NULL};
        const litryn_native_edit_limits limits = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX,
                                                  SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX,
                                                  SIZE_MAX, true,     true};
        litryn_native_edit *v = NULL;
        CHECK(litryn_native_edit_create(allocator, &d, limits, &v) == LITRYN_OK);
        size_t searched = 1;
        for (size_t left = n; left > 1; left /= 2)
        {
            ++searched;
        }
        const size_t pairs = n < 100 ? 4 * n * n : 4000;
        for (size_t pair = 0; pair < pairs; ++pair)
        {
            seed = seed * 6364136223846793005u + 1442695040888963407u;
            const size_t a = n < 100 ? pair / (2 * n) : (size_t)(seed >> 33) % (2 * n);
            const size_t b = n < 100 ? pair % (2 * n) : (size_t)(seed >> 7) % (2 * n);
            const bool expected = range_expected(cells, n, a, b);
            size_t visits = 999;
            CHECK(litryn_native_edit_range_stands(v, id, a, b, &visits) ==
                  (expected ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT));
            CHECK(!expected || cells[a / 2].target == cells[b / 2].target ||
                  visits <= 2 * searched);
            standing += expected;
            refused += !expected;
            /* Every page's, for some hundred of the longer texts' ranges. */
            if (expected && (n < 100 || (n < 10000 && pair < 400)))
            {
                CHECK(test_highlight_is(v, id, a, b, held, held_expected(cells, n, a, b, held)));
                ++painted;
            }
        }
        litryn_native_edit_destroy(v);
        litryn_deallocate(allocator, held, n * sizeof(*held), _Alignof(size_t));
        litryn_deallocate(allocator, bands, (lines + 1) * sizeof(*bands),
                          _Alignof(litryn_line_box));
        litryn_deallocate(allocator, boxes, pages * sizeof(*boxes), _Alignof(litryn_page_box));
        litryn_deallocate(allocator, cells, n * sizeof(*cells), _Alignof(litryn_native_edit_cell));
    }
    CHECK(standing > 1000 && refused > 1000 && across > 100 && painted > 1000);
    printf("PASS %zu ranges that stand and %zu that do not, proved by their ends; %zu highlights "
           "what their cells cover\n",
           standing, refused, painted);
    return 0;
}

/* What a page's reader answers for every two stops of two targets: the range to the focus that
 * stays in the anchor's text, and its highlight. */
static int range_answers(const char *file, const litryn_native_inspection *view,
                         const litryn_native_edit *edit, const litryn_native_edit_cell *cells,
                         size_t count, litryn_inspection_identity id)
{
    size_t scratch[32], components[32];
    const litryn_native_pointer pointer = {.view = view,
                                           .edit = edit,
                                           .identity = id,
                                           .scratch = {scratch, 32},
                                           .components = components,
                                           .capacity = 32};
    FILE *rows = fopen(file, "w");
    CHECK(rows);
    for (size_t a = 0; a < 2 * count; ++a)
        for (size_t b = 0; b < 2 * count; ++b)
        {
            if (cells[a / 2].target == cells[b / 2].target)
                continue;
            litryn_native_edit_hit end = {0};
            size_t visits = 0;
            litryn_result status = litryn_native_pointer_focus(&pointer, a, b, &end);
            if (status == LITRYN_OK)
                status = end.outcome == LITRYN_NATIVE_EDIT_CARET
                             ? litryn_native_edit_range_stands(edit, id, a, end.stop.id, &visits)
                             : LITRYN_ERROR_INVALID_ARGUMENT;
            const bool stands = status == LITRYN_OK;
            fprintf(rows, "%zu %zu %u %zu %zu", a, b, (unsigned)status, stands ? end.stop.id : 0,
                    stands ? visits + end.visits : 0);
            CHECK(!stands || test_highlight_write(rows, edit, id, a, end.stop.id));
            fputc('\n', rows);
        }
    CHECK(!fclose(rows));
    return 0;
}

/* Oracle scans descriptors, independently of all retained native indexes. */
static int cross_range_oracle(const char *filename, const char *answers)
{
    const litryn_inspection_identity id = {1, 2, 3, 4, 5, 6};
    litryn_native_edit_cell cells[] = {{.target = 0,
                                        .page = 0,
                                        .line = 0,
                                        .cluster = 0,
                                        .start = 0,
                                        .length = 2,
                                        .left = 0,
                                        .top = 0,
                                        .right = 20,
                                        .bottom = 10,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 7,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       {.target = 1,
                                        .page = 0,
                                        .line = 0,
                                        .cluster = 1,
                                        .start = 2,
                                        .length = 2,
                                        .left = 20,
                                        .top = 0,
                                        .right = 40,
                                        .bottom = 10,
                                        .rtl = true,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 7,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       {.target = 1,
                                        .page = 0,
                                        .line = 1,
                                        .cluster = 2,
                                        .start = 4,
                                        .length = 1,
                                        .left = 0,
                                        .top = 20,
                                        .right = 0,
                                        .bottom = 30,
                                        .rtl = false,
                                        .suppressed = true,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 7,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       {.target = 2,
                                        .page = 0,
                                        .line = 1,
                                        .cluster = 3,
                                        .start = 5,
                                        .length = 2,
                                        .left = 0,
                                        .top = 20,
                                        .right = 20,
                                        .bottom = 30,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 7,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       {.target = 3,
                                        .page = 0,
                                        .line = 2,
                                        .cluster = SIZE_MAX,
                                        .start = 7,
                                        .length = 0,
                                        .left = 0,
                                        .top = 40,
                                        .right = 100,
                                        .bottom = 50,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH,
                                        .singleton_right = false,
                                        .navigation_group = 7,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       {.target = 4,
                                        .page = 1,
                                        .line = 3,
                                        .cluster = SIZE_MAX,
                                        .start = 7,
                                        .length = 0,
                                        .left = 0,
                                        .top = 0,
                                        .right = 100,
                                        .bottom = 10,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH,
                                        .singleton_right = false,
                                        .navigation_group = 7,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       {.target = 5,
                                        .page = 1,
                                        .line = 4,
                                        .cluster = 4,
                                        .start = 7,
                                        .length = 2,
                                        .left = 0,
                                        .top = 20,
                                        .right = 20,
                                        .bottom = 30,
                                        .rtl = true,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 7,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       {.target = 6,
                                        .page = 1,
                                        .line = 4,
                                        .cluster = 5,
                                        .start = 10,
                                        .length = 2,
                                        .left = 40,
                                        .top = 20,
                                        .right = 60,
                                        .bottom = 30,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 7,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       {.target = 7,
                                        .page = 1,
                                        .line = 5,
                                        .cluster = 6,
                                        .start = 12,
                                        .length = 1,
                                        .left = 0,
                                        .top = 40,
                                        .right = 20,
                                        .bottom = 50,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 8,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       {.target = 8,
                                        .page = 2,
                                        .line = 6,
                                        .cluster = SIZE_MAX,
                                        .start = 13,
                                        .length = 0,
                                        .left = 20,
                                        .top = 0,
                                        .right = 100,
                                        .bottom = 10,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_VACANT_GAP,
                                        .singleton_right = false,
                                        .navigation_group = 7,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       {.target = 9,
                                        .page = 2,
                                        .line = 7,
                                        .cluster = 7,
                                        .start = 13,
                                        .length = 2,
                                        .left = 0,
                                        .top = 20,
                                        .right = 20,
                                        .bottom = 30,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 7,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       /* Two line breaks in a row: an empty line, and another
                                        * text after the second. */
                                       {.target = 9,
                                        .page = 2,
                                        .line = 8,
                                        .cluster = SIZE_MAX,
                                        .start = 15,
                                        .length = 1,
                                        .top = 40,
                                        .bottom = 50,
                                        .suppressed = true,
                                        .kind = LITRYN_NATIVE_EDIT_SOURCE_BREAK,
                                        .navigation_group = 7},
                                       {.target = 9,
                                        .page = 2,
                                        .line = 8,
                                        .cluster = SIZE_MAX,
                                        .start = 16,
                                        .top = 40,
                                        .right = 100,
                                        .bottom = 50,
                                        .kind = LITRYN_NATIVE_EDIT_HARDLINE,
                                        .navigation_group = 7},
                                       {.target = 10,
                                        .page = 2,
                                        .line = 9,
                                        .cluster = SIZE_MAX,
                                        .start = 16,
                                        .length = 1,
                                        .top = 60,
                                        .bottom = 70,
                                        .suppressed = true,
                                        .kind = LITRYN_NATIVE_EDIT_SOURCE_BREAK,
                                        .navigation_group = 7},
                                       {.target = 10,
                                        .page = 2,
                                        .line = 9,
                                        .cluster = 8,
                                        .start = 17,
                                        .length = 2,
                                        .top = 60,
                                        .right = 20,
                                        .bottom = 70,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .navigation_group = 7}};
    const size_t count = sizeof(cells) / sizeof(cells[0]);
    litryn_page_box boxes_d[3];
    test_page_boxes(boxes_d, 3);
    const litryn_native_edit_descriptors d = {id,    11,      3,     10,   9,    cells,
                                              count, boxes_d, false, NULL, NULL, NULL};
    const litryn_native_edit_limits limits = {20, 100, 100, 1000000, 10000, 100000,
                                              20, 20,  20,  false,   false};
    test_allocator_state memory = {0};
    litryn_native_edit *owner = NULL;
    CHECK(litryn_native_edit_create(test_allocator_make(&memory), &d, limits, &owner) == LITRYN_OK);
    CHECK(!deferred_index(litryn_allocator_system(), &d, limits, owner, id));
    const size_t allocations = memory.attempts;
    size_t cases = 0;
    size_t maximum = 0;
    size_t maximum_anchor = 0;
    size_t maximum_focus = 0;
    size_t maximum_page = 0;
    litryn_vector patches = test_patches();
    for (size_t a = 0; a < count * 2; ++a)
        for (size_t b = 0; b < count * 2; ++b)
        {
            const litryn_native_edit_cell *ac = &cells[a / 2];
            const litryn_native_edit_cell *bc = &cells[b / 2];
            if (ac->target == bc->target)
                continue; /* Existing same-target oracle remains separate. */
            /* A text's two stops, or an empty line's one. */
            const bool empty[2] = {holds_no_text(ac), holds_no_text(bc)};
            bool valid = (empty[0] ? a % 2 == 0 : ac->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER) &&
                         (empty[1] ? b % 2 == 0 : bc->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER) &&
                         !ac->suppressed && !bc->suppressed &&
                         ac->navigation_group == bc->navigation_group;
            const size_t at[2] = {ac->start + (((a % 2 != 0) != ac->rtl) ? ac->length : 0),
                                  bc->start + (((b % 2 != 0) != bc->rtl) ? bc->length : 0)};
            valid = valid && (at[0] != at[1] || empty[0] || empty[1]);
            size_t expected[32];
            const size_t n = valid ? held_expected(cells, count, a, b, expected) : 0;
            size_t read = 999;
            CHECK(litryn_native_edit_range_stands(owner, id, a, b, &read) ==
                      (valid ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT) &&
                  (valid ? read <= 8 : read == 999));
            CHECK(!valid || test_highlight_is(owner, id, a, b, expected, n));
            for (size_t page = 0; valid && page < d.pages; ++page)
            {
                size_t visits = 0;
                CHECK(litryn_native_edit_highlight(owner, id, a, b, page, &patches, &visits) ==
                      LITRYN_OK);
                if (visits > maximum)
                {
                    maximum = visits;
                    maximum_anchor = a;
                    maximum_focus = b;
                    maximum_page = page;
                }
            }
            ++cases;
        }
    CHECK(memory.attempts == allocations);
    for (size_t fail = 1; fail <= allocations; ++fail)
    {
        test_allocator_state m = {.fail_on_attempt = fail};
        litryn_native_edit *candidate = owner;
        CHECK(litryn_native_edit_create(test_allocator_make(&m), &d, limits, &candidate) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              candidate == owner && !m.live_count);
        m.fail_on_attempt = 0;
        CHECK(litryn_native_edit_create(test_allocator_make(&m), &d, limits, &candidate) ==
              LITRYN_OK);
        litryn_native_edit_destroy(candidate);
        CHECK(!m.live_count && !m.metadata_error);
    }
    for (unsigned axis = 0; axis < 2; ++axis)
        for (int delta = -1; delta <= 1; ++delta)
        {
            litryn_native_edit_limits l = limits;
            size_t required =
                axis ? litryn_native_edit_construction(owner) : litryn_native_edit_storage(owner);
            size_t bound = delta < 0 ? required - 1 : required + (size_t)delta;
            if (axis)
                l.construction_visits = bound;
            else
                l.storage_bytes = bound;
            litryn_native_edit *candidate = owner;
            litryn_result status =
                litryn_native_edit_create(test_allocator_make(&memory), &d, l, &candidate);
            if (delta < 0)
                CHECK(status == LITRYN_ERROR_LIMIT && candidate == owner);
            else
            {
                CHECK(status == LITRYN_OK);
                litryn_native_edit_destroy(candidate);
            }
        }
    /* Charge even a page search that spends more than the entire budget. */
    const size_t budgets[] = {1, maximum - 1, maximum, maximum + 1};
    for (size_t i = 0; i < sizeof(budgets) / sizeof(budgets[0]); ++i)
    {
        const size_t limit = budgets[i];
        litryn_native_edit_limits l = limits;
        l.visits = limit;
        litryn_native_edit *candidate = NULL;
        CHECK(litryn_native_edit_create(test_allocator_make(&memory), &d, l, &candidate) ==
              LITRYN_OK);
        size_t w = 999;
        const litryn_result status = litryn_native_edit_highlight(
            candidate, id, maximum_anchor, maximum_focus, maximum_page, &patches, &w);
        if (limit < maximum)
            CHECK(status == LITRYN_ERROR_LIMIT && w == 999 && !patches.length);
        else
            CHECK(status == LITRYN_OK && w == maximum && patches.length);
        litryn_native_edit_destroy(candidate);
    }
    size_t work = 999;
    CHECK(litryn_native_edit_highlight(owner, id, maximum_anchor, maximum_focus, d.pages, &patches,
                                       &work) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !patches.length && work == 999);
    litryn_vector_destroy(&patches);
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state m = {.fail_on_attempt = fail};
        CHECK(litryn_vector_init(&patches, test_allocator_make(&m),
                                 sizeof(litryn_native_edit_patch),
                                 _Alignof(litryn_native_edit_patch)) == LITRYN_OK);
        const litryn_result result = litryn_native_edit_highlight(
            owner, id, maximum_anchor, maximum_focus, maximum_page, &patches, &work);
        if (result != LITRYN_OK)
        {
            CHECK(result == LITRYN_ERROR_OUT_OF_MEMORY && !patches.length && work == 999);
        }
        else
        {
            CHECK(m.attempts < fail && work == maximum && patches.length);
        }
        litryn_vector_destroy(&patches);
        CHECK(!m.live_count && !m.metadata_error);
        if (result == LITRYN_OK)
        {
            break;
        }
    }
    litryn_inspection_region regions[15];
    size_t contributors[15] = {0};
    size_t nr = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_native_edit_cell *c = &cells[i];
        if (c->suppressed)
            continue;
        regions[nr] = (litryn_inspection_region){.left = c->left,
                                                 .right = c->right,
                                                 .top = c->top,
                                                 .bottom = c->bottom,
                                                 .page = (litryn_u32)(c->page),
                                                 .line = (litryn_u32)(c->line),
                                                 .cluster = c->cluster,
                                                 .first_contributor = (litryn_u32)(nr),
                                                 .contributor_count = 1,
                                                 .kind = holds_no_text(c) ? LITRYN_INSPECTION_BLANK
                                                         : c->kind == LITRYN_NATIVE_EDIT_VACANT_GAP
                                                             ? LITRYN_INSPECTION_GAP
                                                             : LITRYN_INSPECTION_CELL,
                                                 .edit_state = LITRYN_INSPECTION_EDIT_TARGET,
                                                 .edit_target = c->target};
        ++nr;
    }
    const litryn_inspection_component component = {SIZE_MAX, 1};
    const litryn_inspection_descriptors desc = {
        id, 3, 10, 9, &component, 1, regions, nr, contributors, nr, 11, .page_boxes = d.page_boxes};
    const litryn_inspection_limits il = {100, 1000000, 100, 100000, 100, 100, false, false, 0};
    litryn_native_inspection *inspection = NULL;
    litryn_native_inspection *decoded = NULL;
    litryn_native_edit *edit = NULL;
    litryn_vector packet = {0};
    CHECK(litryn_native_inspection_create(test_allocator_make(&memory), &desc, il, &inspection) ==
          LITRYN_OK);
    CHECK(litryn_native_inspection_encode(test_allocator_make(&memory), inspection, owner, 1000000,
                                          &packet) == LITRYN_OK);
    CHECK(litryn_native_inspection_decode(test_allocator_make(&memory), packet.data, packet.length,
                                          1000000, il, &decoded, &edit) == LITRYN_OK);
    if (filename)
    {
        FILE *f = fopen(filename, "wb");
        CHECK(f && fwrite(packet.data, 1, packet.length, f) == packet.length && !fclose(f));
    }
    if (answers)
        CHECK(!range_answers(answers, inspection, owner, cells, count, id));
    printf("cross-target ranges: %zu independent cases, %zu allocation sites, %zu storage bytes, "
           "at most %zu visits a page, zero query allocations\n",
           cases, allocations, litryn_native_edit_storage(owner), maximum);
    litryn_native_edit_destroy(edit);
    litryn_native_inspection_destroy(decoded);
    litryn_vector_destroy(&packet);
    litryn_native_inspection_destroy(inspection);
    litryn_native_edit_destroy(owner);
    CHECK(!memory.live_count && !memory.metadata_error);
    return 0;
}
#endif
