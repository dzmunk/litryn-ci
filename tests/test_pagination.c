#include "pagination_checks.h"
#include <string.h>

/* How far a line stands above and below its baseline. */
typedef struct box
{
    int64_t above, below;
} box;

/* A double of line geometry supplies synthetic paragraphs, spaces and boxes, including legal
 * zero-line spacing and corrupted topology that normal builders never publish. This executable does
 * not call the real reader; the integration suite separately links and exercises the complete
 * ordinary chain. */
typedef struct doubled
{
    litryn_line_geometry geometry; /* First: the address a stack is given. */
    const litryn_lineflow_paragraph *paragraphs;
    const litryn_line_geometry_space *spaces;
    size_t paragraph_count;
    const box *boxes;
    size_t line_count;
} doubled;

litryn_result litryn_line_geometry_read(const litryn_line_geometry *geometry,
                                        litryn_line_geometry_reader *out)
{
    const doubled *d = (const doubled *)(const void *)geometry;
    *out = (litryn_line_geometry_reader){.geometry = geometry,
                                         .composed = {.paragraph_array = d->paragraphs,
                                                      .paragraph_count = d->paragraph_count,
                                                      .line_count = d->line_count}};
    return LITRYN_OK;
}

litryn_result litryn_line_geometry_line_at(litryn_line_geometry_reader *r, size_t i,
                                           litryn_line_geometry_line *out)
{
    const doubled *d = (const doubled *)(const void *)r->geometry;
    *out = (litryn_line_geometry_line){.above_baseline = d->boxes[i].above,
                                       .below_baseline = d->boxes[i].below};
    return LITRYN_OK;
}

litryn_result litryn_line_geometry_space_at(litryn_line_geometry_reader *r, size_t i,
                                            litryn_line_geometry_space *out)
{
    const doubled *d = (const doubled *)(const void *)r->geometry;
    *out = d->spaces ? d->spaces[i] : (litryn_line_geometry_space){0};
    return LITRYN_OK;
}

static uint64_t suite = UINT64_C(14695981039346656037);

static bool inspect(const doubled *input, int64_t capacity, size_t pages, size_t blanks,
                    size_t overs, size_t snaps)
{
    litryn_pagination_request q = {&input->geometry, capacity};
    litryn_pagination_report r;
    litryn_pagination_view v;
    test_allocator_state a = {0};
    CHECK(litryn_pagination_build(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
    CHECK(litryn_pagination_get(r.result, &v) == LITRYN_OK && v.geometry == &input->geometry);
    CHECK(page_verify(&input->geometry, &v, &r.work));
    CHECK(v.page_count == pages && r.work.blank_pages == blanks && r.work.overfull_pages == overs &&
          r.work.snapped_boundaries == snaps);
    if (v.line_count)
    {
        CHECK(test_allocator_size(&a, v.lines) == v.line_count * sizeof(*v.lines));
    }
    else
    {
        CHECK(v.lines == NULL);
    }
    suite = page_hash(suite, page_fingerprint(&v, &r.work));
    litryn_pagination_destroy(r.result);
    CHECK(!a.live_count && !a.metadata_error);
    return true;
}

static bool boundaries(void)
{
    litryn_lineflow_paragraph p = {.line_count = 2};
    box boxes[3] = {{12, 8}, {18, 12}};
    doubled v = {.paragraphs = &p, .paragraph_count = 1, .boxes = boxes, .line_count = 2};
    CHECK(inspect(&v, 50, 1, 0, 0, 0)); /* exact fit/end */
    CHECK(inspect(&v, 20, 2, 0, 1, 0)); /* exact next start, then oversized */
    CHECK(inspect(&v, 30, 2, 0, 0, 1)); /* snap, then exact fit */
    boxes[0].below = 18;
    boxes[1].above = 8;
    boxes[1].below = 32;
    CHECK(inspect(&v, 50, 2, 0, 0, 1));
    boxes[0].above = 40;
    boxes[0].below = 20;
    p.line_count = v.line_count = 1;
    CHECK(inspect(&v, 40, 1, 0, 1, 0));
    const box three[3] = {{10, 10}, {30, 30}, {10, 10}};
    p.line_count = v.line_count = 3;
    v.boxes = three;
    CHECK(inspect(&v, 40, 3, 0, 1, 1));
    /* Near INT64_MAX: nominal endpoint clips by subtraction, never overflows. */
    p.line_count = 0;
    const litryn_line_geometry_space most = {.before = INT64_MAX};
    CHECK(inspect(&(doubled){.paragraphs = &p, .spaces = &most, .paragraph_count = 1},
                  INT64_MAX - 1, 2, 2, 0, 0));
    CHECK(inspect(&(doubled){0}, 50, 0, 0, 0, 0));
    puts("pagination exact fit/start/end, snap, oversized-before/after, zero extent and INT64_MAX "
         "clipping");
    return true;
}

static bool spacing(void)
{
    litryn_lineflow_paragraph p[2] = {{.line_count = 1},
                                      {.input_paragraph = 1, .first_line = 1, .line_count = 1}};
    litryn_line_geometry_space spaces[2] = {{120, 130}, {10, 120}};
    const box boxes[2] = {{10, 10}, {10, 10}};
    CHECK(inspect(&(doubled){.paragraphs = p,
                             .spaces = spaces,
                             .paragraph_count = 2,
                             .boxes = boxes,
                             .line_count = 2},
                  50, 9, 7, 0, 0));
    p[0].line_count = 0;
    spaces[0] = (litryn_line_geometry_space){17, 6};
    CHECK(inspect(&(doubled){.paragraphs = p, .spaces = spaces, .paragraph_count = 1}, 10, 3, 3, 0,
                  0));
    puts("pagination retains leading/inter/trailing spacing and pure whitespace pages");
    return true;
}

static bool malformed(void)
{
    litryn_lineflow_paragraph p[2] = {{.line_count = 2},
                                      {.input_paragraph = 1, .first_line = 2, .line_count = 1}};
    litryn_line_geometry_space spaces[2] = {{3, 5}, {7, 11}};
    const box boxes[3] = {{10, 10}, {10, 10}, {10, 10}};
    doubled input = {
        .paragraphs = p, .spaces = spaces, .paragraph_count = 2, .boxes = boxes, .line_count = 3};
    litryn_pagination_request q = {&input.geometry, 50};
    litryn_pagination_report sentinel;
    litryn_pagination_report r;
    memset(&sentinel, 0x5a, sizeof(sentinel));
    for (unsigned bad = 0; bad < 6; ++bad)
    {
        const litryn_lineflow_paragraph saved[2] = {p[0], p[1]};
        const doubled whole = input;
        p[0].first_line += bad == 0;
        p[1].first_line -= bad == 1;
        p[1].line_count = bad == 2 ? SIZE_MAX : p[1].line_count;
        p[0].line_count = bad == 3 ? 0 : p[0].line_count;
        input.paragraph_count = bad == 4 ? 0 : input.paragraph_count;
        input.line_count += bad == 5; /* More lines than the paragraphs have. */
        test_allocator_state a = {0};
        memcpy(&r, &sentinel, sizeof(r));
        CHECK(litryn_pagination_build(test_allocator_make(&a), &q, &r) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(!a.attempts && !memcmp(&r, &sentinel, sizeof(r)));
        memcpy(p, saved, sizeof(p));
        input = whole;
    }
    for (int64_t capacity = -1; capacity <= 0; ++capacity)
    {
        q.page_block_extent = capacity;
        memcpy(&r, &sentinel, sizeof(r));
        CHECK(litryn_pagination_build(litryn_allocator_system(), &q, &r) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(!memcmp(&r, &sentinel, sizeof(r)));
    }
    /* What does not fit after what stands before it: space, a line, the space after the last. */
    for (unsigned most = 0; most < 3; ++most)
    {
        const litryn_line_geometry_space saved[2] = {spaces[0], spaces[1]};
        spaces[most == 1 ? 1 : 0].before = most == 1 ? INT64_MAX - 60 : 3;
        spaces[1].after = most == 2 ? INT64_MAX : 11;
        spaces[0].after = most ? 5 : INT64_MAX;
        q.page_block_extent = 50;
        test_allocator_state a = {0};
        memcpy(&r, &sentinel, sizeof(r));
        CHECK(litryn_pagination_build(test_allocator_make(&a), &q, &r) == LITRYN_ERROR_LIMIT);
        CHECK(!a.attempts && !memcmp(&r, &sentinel, sizeof(r)));
        memcpy(spaces, saved, sizeof(spaces));
    }
    /* More whitespace pages than can be counted. */
    p[0].line_count = 0;
    spaces[0] = (litryn_line_geometry_space){.before = INT64_MAX};
    input = (doubled){.paragraphs = p, .spaces = spaces, .paragraph_count = 1};
    q.page_block_extent = 1;
    test_allocator_state a = {0};
    memcpy(&r, &sentinel, sizeof(r));
    CHECK(litryn_pagination_build(test_allocator_make(&a), &q, &r) == LITRYN_ERROR_LIMIT);
    CHECK(!a.attempts && !memcmp(&r, &sentinel, sizeof(r)));
    CHECK(litryn_pagination_get(NULL, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_pagination_build(litryn_allocator_system(), NULL, &r) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_pagination_destroy(NULL);
    puts("pagination refuses 6 malformed topologies and 4 overflows before allocation");
    return true;
}

static bool allocations_and_work(void)
{
    litryn_lineflow_paragraph p = {.line_count = 1};
    litryn_line_geometry_space space = {257, 257};
    const box one = {10, 10};
    doubled input = {
        .paragraphs = &p, .spaces = &space, .paragraph_count = 1, .boxes = &one, .line_count = 1};
    litryn_pagination_request q = {&input.geometry, 3};
    litryn_pagination_report r;
    litryn_pagination_report sentinel;
    litryn_pagination_view v;
    test_allocator_state a = {0};
    CHECK(litryn_pagination_build(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
    CHECK(litryn_pagination_get(r.result, &v) == LITRYN_OK &&
          page_verify(&input.geometry, &v, &r.work));
    size_t attempts = a.attempts;
    suite = page_hash(suite, page_fingerprint(&v, &r.work));
    litryn_pagination_destroy(r.result);
    CHECK(!a.live_count);
    memset(&sentinel, 0x5a, sizeof(sentinel));
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        a = (test_allocator_state){.fail_on_attempt = fail};
        memcpy(&r, &sentinel, sizeof(r));
        CHECK(litryn_pagination_build(test_allocator_make(&a), &q, &r) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);
        a.fail_on_attempt = 0;
        CHECK(litryn_pagination_build(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
        litryn_pagination_destroy(r.result);
        CHECK(!a.live_count && !a.metadata_error);
    }
    printf("pagination allocation sweep: %zu attempts, every failure atomic/retry clean\n",
           attempts);
    p.line_count = 0;
    space = (litryn_line_geometry_space){.before = 1000000};
    input = (doubled){.paragraphs = &p, .spaces = &space, .paragraph_count = 1};
    q.page_block_extent = 37;
    a = (test_allocator_state){0};
    CHECK(litryn_pagination_build(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
    CHECK(litryn_pagination_get(r.result, &v) == LITRYN_OK &&
          page_verify(&input.geometry, &v, &r.work));
    CHECK(r.work.pages == 27028 && r.work.blank_pages == 27028 && r.work.lines_examined == 0 &&
          !r.work.overfull_pages);
    printf("pagination whitespace: pages=%zu blank=%zu lines_examined=%zu allocations=%zu "
           "fingerprint=%016llx\n",
           r.work.pages, r.work.blank_pages, r.work.lines_examined, a.attempts,
           (unsigned long long)page_fingerprint(&v, &r.work));
    suite = page_hash(suite, page_fingerprint(&v, &r.work));
    litryn_pagination_destroy(r.result);
    CHECK(!a.live_count && !a.metadata_error);
    return true;
}

int main(void)
{
    if (!boundaries() || !spacing() || !malformed() || !allocations_and_work())
    {
        return 1;
    }
    printf("pagination value fingerprint=%016llx\n", (unsigned long long)suite);
    return suite == UINT64_C(0x0aead41c520f7987) ? 0 : 1;
}
