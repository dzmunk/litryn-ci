#include "pagination_checks.h"
#include <string.h>

/* A reader double supplies synthetic published block values, each paragraph's from its own outer
 * start, including legal zero-line spacing and corrupted topology that normal builders never
 * publish. This executable does not call the real block builder; the integration suite
 * separately links and exercises the complete ordinary chain. */
struct litryn_block_layout_result
{
    const litryn_block_layout_paragraph *paragraphs;
    size_t paragraph_count;
    const litryn_block_layout_line *lines;
    size_t line_count;
};

litryn_result litryn_block_layout_read(const litryn_block_layout_result *r,
                                       litryn_block_layout_reader *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_block_layout_reader){
        .paragraph_count = r->paragraph_count, .line_count = r->line_count, .result = r};
    return LITRYN_OK;
}

litryn_block_layout_paragraph litryn_block_layout_paragraph_at(litryn_block_layout_reader *r,
                                                               size_t paragraph)
{
    return r->result->paragraphs[paragraph];
}

litryn_block_layout_line litryn_block_layout_line_at(litryn_block_layout_reader *r, size_t line)
{
    return r->result->lines[line];
}

static uint64_t suite = UINT64_C(14695981039346656037);

static bool inspect(litryn_block_layout_result input, int64_t capacity, size_t pages, size_t blanks,
                    size_t overs, size_t snaps)
{
    litryn_block_layout_reader b;
    CHECK(litryn_block_layout_read(&input, &b) == LITRYN_OK);
    litryn_pagination_request q = {&input, capacity};
    litryn_pagination_report r;
    litryn_pagination_view v;
    test_allocator_state a = {0};
    CHECK(litryn_pagination_build(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
    CHECK(litryn_pagination_get(r.result, &v) == LITRYN_OK && v.layout == &input);
    CHECK(page_verify(&b, &v, &r.work));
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
    litryn_block_layout_paragraph p = {.line_count = 2, .content_end = 50, .outer_end = 50};
    litryn_block_layout_line lines[3] = {
        {.block_start = 0, .baseline = 12, .block_end = 20},
        {.input_line = 1, .block_start = 20, .baseline = 38, .block_end = 50}};
    litryn_block_layout_result v = {
        .paragraphs = &p, .paragraph_count = 1, .lines = lines, .line_count = 2};
    CHECK(inspect(v, 50, 1, 0, 0, 0)); /* exact fit/end */
    CHECK(inspect(v, 20, 2, 0, 1, 0)); /* exact next start, then oversized */
    CHECK(inspect(v, 30, 2, 0, 0, 1)); /* snap, then exact fit */
    lines[0].block_end = 30;
    lines[1].block_start = 30;
    lines[1].block_end = 70;
    p.content_end = p.outer_end = 70;
    CHECK(inspect(v, 50, 2, 0, 0, 1));
    lines[0] = (litryn_block_layout_line){.baseline = 40, .block_end = 60};
    p.line_count = v.line_count = 1;
    p.content_end = p.outer_end = 60;
    CHECK(inspect(v, 40, 1, 0, 1, 0));
    lines[0] = (litryn_block_layout_line){.baseline = 10, .block_end = 20};
    lines[1] = (litryn_block_layout_line){
        .input_line = 1, .block_start = 20, .baseline = 50, .block_end = 80};
    lines[2] = (litryn_block_layout_line){
        .input_line = 2, .block_start = 80, .baseline = 90, .block_end = 100};
    p.line_count = v.line_count = 3;
    p.content_end = p.outer_end = 100;
    CHECK(inspect(v, 40, 3, 0, 1, 1));
    /* Near INT64_MAX: nominal endpoint clips by subtraction, never overflows. */
    p = (litryn_block_layout_paragraph){.before = INT64_MAX,
                                        .content_start = INT64_MAX,
                                        .content_end = INT64_MAX,
                                        .outer_end = INT64_MAX};
    v = (litryn_block_layout_result){.paragraphs = &p, .paragraph_count = 1};
    CHECK(inspect(v, INT64_MAX - 1, 2, 2, 0, 0));
    CHECK(inspect((litryn_block_layout_result){0}, 50, 0, 0, 0, 0));
    puts("pagination exact fit/start/end, snap, oversized-before/after, zero extent and INT64_MAX "
         "clipping");
    return true;
}

static bool spacing(void)
{
    litryn_block_layout_paragraph p[2] = {{.line_count = 1,
                                           .before = 120,
                                           .after = 130,
                                           .content_start = 120,
                                           .content_end = 140,
                                           .outer_end = 270},
                                          {.input_paragraph = 1,
                                           .first_line = 1,
                                           .line_count = 1,
                                           .before = 10,
                                           .after = 120,
                                           .content_start = 10,
                                           .content_end = 30,
                                           .outer_end = 150}};
    litryn_block_layout_line l[2] = {
        {.block_start = 120, .baseline = 130, .block_end = 140},
        {.input_line = 1, .paragraph = 1, .block_start = 10, .baseline = 20, .block_end = 30}};
    litryn_block_layout_result v = {
        .paragraphs = p, .paragraph_count = 2, .lines = l, .line_count = 2};
    CHECK(inspect(v, 50, 9, 7, 0, 0));
    p[0] = (litryn_block_layout_paragraph){
        .before = 17, .after = 6, .content_start = 17, .content_end = 17, .outer_end = 23};
    v = (litryn_block_layout_result){.paragraphs = p, .paragraph_count = 1};
    CHECK(inspect(v, 10, 3, 3, 0, 0));
    /* Gaps inside content are legal ordered intervals for pagination. */
    p[0] = (litryn_block_layout_paragraph){.line_count = 2, .content_end = 30, .outer_end = 30};
    l[0] = (litryn_block_layout_line){.baseline = 5, .block_end = 10};
    l[1] = (litryn_block_layout_line){
        .input_line = 1, .block_start = 20, .baseline = 25, .block_end = 30};
    v = (litryn_block_layout_result){
        .paragraphs = p, .paragraph_count = 1, .lines = l, .line_count = 2};
    CHECK(inspect(v, 10, 3, 1, 0, 0));
    puts("pagination retains leading/inter/trailing spacing and pure whitespace pages");
    return true;
}

static bool malformed(void)
{
    litryn_block_layout_paragraph p[2] = {{.line_count = 2,
                                           .before = 3,
                                           .after = 5,
                                           .content_start = 3,
                                           .content_end = 43,
                                           .outer_end = 48},
                                          {.input_paragraph = 1,
                                           .first_line = 2,
                                           .line_count = 1,
                                           .before = 7,
                                           .after = 11,
                                           .content_start = 7,
                                           .content_end = 27,
                                           .outer_end = 38}};
    litryn_block_layout_line l[3] = {
        {.block_start = 3, .baseline = 13, .block_end = 23},
        {.input_line = 1, .block_start = 23, .baseline = 33, .block_end = 43},
        {.input_line = 2, .paragraph = 1, .block_start = 7, .baseline = 17, .block_end = 27}};
    litryn_block_layout_result v = {
        .paragraphs = p, .paragraph_count = 2, .lines = l, .line_count = 3};
    litryn_block_layout_paragraph savedp[2];
    litryn_block_layout_line savedl[3];
    memcpy(savedp, p, sizeof(p));
    memcpy(savedl, l, sizeof(l));
    litryn_block_layout_result input = v;
    litryn_pagination_request q = {&input, 50};
    litryn_pagination_report sentinel;
    litryn_pagination_report r;
    memset(&sentinel, 0x5a, sizeof(sentinel));
    static const unsigned cases[] = {1,  2,  3,  6,  7,  8,  9,  10, 12, 13,
                                     14, 15, 16, 17, 18, 19, 20, 21, 24};
    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); ++k)
    {
        switch (cases[k])
        {
            case 1:
                p[0].first_line = 1;
                break;
            case 2:
                p[1].first_line = 1;
                break;
            case 3:
                p[1].line_count = SIZE_MAX;
                break;
            case 6:
                p[0].before = -1;
                break;
            case 7:
                p[0].after = -1;
                break;
            case 8:
                p[0].content_start++;
                break;
            case 9:
                p[0].content_end = 2;
                break;
            case 10:
                p[0].outer_end++;
                break;
            case 12:
                l[0].paragraph = 1;
                break;
            case 13:
                l[0].block_start = -1;
                break;
            case 14:
                l[0].block_end = l[0].block_start;
                break;
            case 15:
                l[0].baseline = 2;
                break;
            case 16:
                l[0].baseline = 24;
                break;
            case 17:
                l[1].block_start = 22;
                break;
            case 18:
                l[0].block_start = 4;
                break;
            case 19:
                l[1].block_end = 42;
                break;
            case 20:
                l[2].block_end = 87;
                break;
            case 21:
                p[0].line_count = 0;
                break;
            case 24:
                input.paragraph_count = 0;
                break;
        }
        test_allocator_state a = {0};
        memcpy(&r, &sentinel, sizeof(r));
        CHECK(litryn_pagination_build(test_allocator_make(&a), &q, &r) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(!a.attempts && !memcmp(&r, &sentinel, sizeof(r)));
        memcpy(p, savedp, sizeof(p));
        memcpy(l, savedl, sizeof(l));
        input = v;
    }
    for (int64_t capacity = -1; capacity <= 0; ++capacity)
    {
        q.page_block_extent = capacity;
        memcpy(&r, &sentinel, sizeof(r));
        CHECK(litryn_pagination_build(litryn_allocator_system(), &q, &r) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(!memcmp(&r, &sentinel, sizeof(r)));
    }
    q.page_block_extent = 50;
    /* The second paragraph fits from its own start, not after the first. */
    p[1] = (litryn_block_layout_paragraph){.input_paragraph = 1,
                                           .first_line = 2,
                                           .line_count = 1,
                                           .before = INT64_MAX - 30,
                                           .content_start = INT64_MAX - 30,
                                           .content_end = INT64_MAX - 10,
                                           .outer_end = INT64_MAX - 10};
    l[2] = (litryn_block_layout_line){.input_line = 2,
                                      .paragraph = 1,
                                      .block_start = INT64_MAX - 30,
                                      .baseline = INT64_MAX - 20,
                                      .block_end = INT64_MAX - 10};
    memcpy(&r, &sentinel, sizeof(r));
    CHECK(litryn_pagination_build(litryn_allocator_system(), &q, &r) == LITRYN_ERROR_LIMIT);
    CHECK(!memcmp(&r, &sentinel, sizeof(r)));
    memcpy(p, savedp, sizeof(p));
    memcpy(l, savedl, sizeof(l));
    p[0].after = INT64_MAX;
    CHECK(litryn_pagination_build(litryn_allocator_system(), &q, &r) == LITRYN_ERROR_LIMIT);
    CHECK(!memcmp(&r, &sentinel, sizeof(r)));
    memcpy(p, savedp, sizeof(p));
    p[0] = (litryn_block_layout_paragraph){.before = INT64_MAX,
                                           .content_start = INT64_MAX,
                                           .content_end = INT64_MAX,
                                           .outer_end = INT64_MAX};
    input = (litryn_block_layout_result){.paragraphs = p, .paragraph_count = 1};
    q.page_block_extent = 1;
    test_allocator_state a = {0};
    CHECK(litryn_pagination_build(test_allocator_make(&a), &q, &r) == LITRYN_ERROR_LIMIT);
    CHECK(!a.attempts && !memcmp(&r, &sentinel, sizeof(r)));
    CHECK(litryn_pagination_get(NULL, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_pagination_build(litryn_allocator_system(), NULL, &r) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_pagination_destroy(NULL);
    puts("pagination refuses 19 malformed topologies before allocation; checked spacing/count "
         "overflow");
    return true;
}

static bool allocations_and_work(void)
{
    litryn_block_layout_paragraph p = {.line_count = 1,
                                       .before = 257,
                                       .after = 257,
                                       .content_start = 257,
                                       .content_end = 277,
                                       .outer_end = 534};
    litryn_block_layout_line l = {.block_start = 257, .baseline = 267, .block_end = 277};
    litryn_block_layout_result input = {
        .paragraphs = &p, .paragraph_count = 1, .lines = &l, .line_count = 1};
    litryn_block_layout_reader read;
    litryn_pagination_request q = {&input, 3};
    litryn_pagination_report r;
    litryn_pagination_report sentinel;
    litryn_pagination_view v;
    test_allocator_state a = {0};
    CHECK(litryn_pagination_build(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
    CHECK(litryn_pagination_get(r.result, &v) == LITRYN_OK &&
          litryn_block_layout_read(&input, &read) == LITRYN_OK && page_verify(&read, &v, &r.work));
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
    p = (litryn_block_layout_paragraph){
        .before = 1000000, .content_start = 1000000, .content_end = 1000000, .outer_end = 1000000};
    input = (litryn_block_layout_result){.paragraphs = &p, .paragraph_count = 1};
    q.page_block_extent = 37;
    a = (test_allocator_state){0};
    CHECK(litryn_pagination_build(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
    CHECK(litryn_pagination_get(r.result, &v) == LITRYN_OK &&
          litryn_block_layout_read(&input, &read) == LITRYN_OK && page_verify(&read, &v, &r.work));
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
    return suite == UINT64_C(0xd48d4d5bdb9e76bd) ? 0 : 1;
}
