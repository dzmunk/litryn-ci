#include "source_projection.h"
#include "test.h"

#include <string.h>

static bool mapping(void)
{
    /* Explicit independent boundary oracle: BOM, ASCII, æ, emoji, CRLF, CR,
     * LF, combining mark, genuine replacement scalar. */
    const unsigned char bytes[] = "\xef\xbb\xbf"
                                  "A\xc3\xa6\xf0\x9f\x98\x80\r\nB\rC\n\xcc\x81\xef\xbf\xbd";
    const unsigned char projected[] = "A\xc3\xa6\xf0\x9f\x98\x80\nB\nC\n\xcc\x81\xef\xbf\xbd";
    const size_t positions[][2] = {{3, 0},  {4, 1},  {6, 2},  {10, 4},  {12, 5}, {13, 6},
                                   {14, 7}, {15, 8}, {16, 9}, {18, 10}, {21, 11}};
    test_allocator_state state = {0};
    litryn_source_projection *p = NULL;
    CHECK(litryn_source_projection_create(test_allocator_make(&state), bytes, sizeof(bytes) - 1, 7,
                                          SIZE_MAX, &p) == LITRYN_OK);
    const litryn_source_projection_info info = litryn_source_projection_get(p);
    CHECK(info.bom && info.first_eol == LITRYN_SOURCE_EOL_CRLF && info.utf16_length == 11);
    CHECK(info.text_bytes == sizeof(projected) - 1 &&
          !memcmp(info.text, projected, sizeof(projected)));
    CHECK(info.visited_bytes == 2 * (sizeof(bytes) - 1));
    for (size_t i = 0; i < sizeof(positions) / sizeof(positions[0]); ++i)
    {
        size_t got = SIZE_MAX;
        CHECK(litryn_source_projection_to_byte(p, 7, positions[i][1], &got) == LITRYN_OK);
        CHECK(got == positions[i][0]);
        CHECK(litryn_source_projection_to_utf16(p, 7, positions[i][0], &got) == LITRYN_OK);
        CHECK(got == positions[i][1]);
    }
    size_t sentinel = 999;
    CHECK(litryn_source_projection_to_byte(p, 7, 3, &sentinel) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_source_projection_to_utf16(p, 7, 11, &sentinel) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_source_projection_to_utf16(p, 7, 0, &sentinel) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_source_projection_to_byte(p, 8, 0, &sentinel) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(sentinel == 999);
    litryn_source_projection_destroy(p);
    CHECK(!state.live_count && !state.metadata_error);
    for (size_t limit = info.storage_bytes - 1; limit <= info.storage_bytes + 1; ++limit)
    {
        p = NULL;
        const litryn_result r = litryn_source_projection_create(test_allocator_make(&state), bytes,
                                                                sizeof(bytes) - 1, 1, limit, &p);
        CHECK(r == (limit < info.storage_bytes ? LITRYN_ERROR_LIMIT : LITRYN_OK));
        litryn_source_projection_destroy(p);
    }
    return true;
}

static bool failures(void)
{
    const unsigned char bad[][4] = {
        {0}, {0xc0, 0x80}, {0xed, 0xa0, 0x80}, {0xf4, 0x90, 0x80, 0x80}, {0xf0, 0x9f}, {0x80}};
    const size_t lengths[] = {1, 2, 3, 4, 2, 1};
    test_allocator_state state = {0};
    litryn_source_projection *p = NULL;
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); ++i)
    {
        CHECK(litryn_source_projection_create(test_allocator_make(&state), bad[i], lengths[i], 1,
                                              SIZE_MAX, &p) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(!p && !state.live_count);
    }
    for (size_t fail = 1; fail <= 3; ++fail)
    {
        state = (test_allocator_state){.fail_on_attempt = fail};
        CHECK(litryn_source_projection_create(test_allocator_make(&state), "a", 1, 1, SIZE_MAX,
                                              &p) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!p && !state.live_count && !state.metadata_error);
        state.fail_on_attempt = 0;
        CHECK(litryn_source_projection_create(test_allocator_make(&state), "a", 1, 1, SIZE_MAX,
                                              &p) == LITRYN_OK);
        litryn_source_projection_destroy(p);
        p = NULL;
        CHECK(!state.live_count && !state.metadata_error);
    }
    CHECK(litryn_source_projection_create(test_allocator_make(&state), NULL, 0, 1, SIZE_MAX, &p) ==
          LITRYN_OK);
    size_t byte = 1;
    CHECK(litryn_source_projection_to_byte(p, 1, 0, &byte) == LITRYN_OK && byte == 0);
    litryn_source_projection_destroy(p);
    return true;
}

static bool insertion(void)
{
    const char *expected[] = {"a\nb\n", "a\r\nb\r\n", "a\rb\r"};
    for (int policy = 0; policy < 3; ++policy)
    {
        unsigned char *out = NULL;
        size_t length = 99;
        unsigned char *empty = (unsigned char *)(uintptr_t)1;
        size_t empty_length = SIZE_MAX;
        test_allocator_state empty_memory = {0};
        CHECK(litryn_source_projection_insert(test_allocator_make(&empty_memory), NULL, 0,
                                              (litryn_source_eol)policy, 0, &empty,
                                              &empty_length) == LITRYN_OK &&
              !empty && !empty_length && !empty_memory.attempts);
        CHECK(litryn_source_projection_insert(litryn_allocator_system(), "a\nb\n", 4,
                                              (litryn_source_eol)policy, 6, &out,
                                              &length) == LITRYN_OK);
        CHECK(length == strlen(expected[policy]) && !memcmp(out, expected[policy], length));
        litryn_deallocate(litryn_allocator_system(), out, length, 1);
        out = NULL;
        CHECK(litryn_source_projection_insert(litryn_allocator_system(), "\r", 1,
                                              (litryn_source_eol)policy, 6, &out,
                                              &length) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(!out);
    }
    return true;
}

static bool projection_patches(void)
{
    static const struct
    {
        const char *before;
        const char *after;
        size_t from, to, inserted;
    } rows[] = {
        {"Hello world.", "Hello \\strong{world}.", 6, 11, 14},
        {"A😀Z", "A😁Z", 1, 3, 2},
        {"a\r\nb", "a\rb", 3, 3, 0},
        {"\xef\xbb\xbf"
         "abc",
         "abc", 3, 3, 0},
        {"", "日本", 0, 0, 2},
        {"日本", "", 0, 2, 0},
        {"éx", "êx", 0, 1, 1},
        {"abc", "abc", 3, 3, 0},
    };

    test_allocator_state memory = {0};
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        litryn_source_projection *a = NULL;
        litryn_source_projection *b = NULL;
        CHECK(litryn_source_projection_create(test_allocator_make(&memory), rows[i].before,
                                              strlen(rows[i].before), 1, SIZE_MAX,
                                              &a) == LITRYN_OK);
        CHECK(litryn_source_projection_create(test_allocator_make(&memory), rows[i].after,
                                              strlen(rows[i].after), 2, SIZE_MAX, &b) == LITRYN_OK);
        const size_t allocations = memory.attempts;
        litryn_source_projection_patch patch;
        CHECK(litryn_source_projection_difference(a, b, &patch) == LITRYN_OK);
        CHECK(patch.from == rows[i].from && patch.to == rows[i].to &&
              patch.inserted == rows[i].inserted && allocations == memory.attempts);
        CHECK(patch.visited_bytes <= 4 * (strlen(rows[i].before) + strlen(rows[i].after)));
        litryn_source_projection_destroy(a);
        litryn_source_projection_destroy(b);
    }
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

static bool generated_boundary_oracle(void)
{
    static const struct
    {
        const char *source;
        const char *shown;
        size_t units;
    } tokens[] = {{"a", "a", 1},     {"æ", "æ", 1},   {"ø", "ø", 1},   {"😀", "😀", 2},
                  {"\r\n", "\n", 1}, {"\r", "\n", 1}, {"\n", "\n", 1}, {"́", "́", 1},
                  {"\t", "\t", 1},   {"�", "�", 1}};

    char raw[8192] = "\xef\xbb\xbf";
    char shown[8192] = {0};
    size_t bytes[1025];
    size_t units[1025];
    size_t raw_length = 3;
    size_t shown_length = 0;
    size_t total_units = 0;
    litryn_u32 random = 57;
    for (size_t i = 0; i < 1024; ++i)
    {
        bytes[i] = raw_length;
        units[i] = total_units;
        random = random * 1664525u + 1013904223u;
        size_t token = random % 10;
        /* Distinct token EOLs must not accidentally coalesce CR + LF. */
        if (raw_length > 3 && raw[raw_length - 1] == '\r' && tokens[token].source[0] == '\n')
        {
            token = 0;
        }
        const size_t n = strlen(tokens[token].source);
        const size_t m = strlen(tokens[token].shown);
        memcpy(raw + raw_length, tokens[token].source, n);
        memcpy(shown + shown_length, tokens[token].shown, m);
        raw_length += n;
        shown_length += m;
        total_units += tokens[token].units;
    }
    bytes[1024] = raw_length;
    units[1024] = total_units;
    litryn_source_projection *p = NULL;
    CHECK(litryn_source_projection_create(litryn_allocator_system(), raw, raw_length, 17, SIZE_MAX,
                                          &p) == LITRYN_OK);
    const litryn_source_projection_info info = litryn_source_projection_get(p);
    CHECK(info.text_bytes == shown_length && !memcmp(info.text, shown, shown_length));
    for (size_t i = 0; i <= 1024; ++i)
    {
        size_t got = SIZE_MAX;
        CHECK(litryn_source_projection_to_byte(p, 17, units[i], &got) == LITRYN_OK &&
              got == bytes[i]);
        CHECK(litryn_source_projection_to_utf16(p, 17, bytes[i], &got) == LITRYN_OK &&
              got == units[i]);
        if (i < 1024 && units[i + 1] - units[i] == 2)
        {
            got = SIZE_MAX;
            CHECK(litryn_source_projection_to_byte(p, 17, units[i] + 1, &got) ==
                      LITRYN_ERROR_INVALID_ARGUMENT &&
                  got == SIZE_MAX);
        }
        /* Bytes inside a scalar or a CRLF are no boundary. */
        for (size_t inside = bytes[i] + 1; i < 1024 && inside < bytes[i + 1]; ++inside)
        {
            got = SIZE_MAX;
            CHECK(litryn_source_projection_to_utf16(p, 17, inside, &got) ==
                      LITRYN_ERROR_INVALID_ARGUMENT &&
                  got == SIZE_MAX);
        }
    }
    size_t past = SIZE_MAX;
    CHECK(litryn_source_projection_to_utf16(p, 17, raw_length + 1, &past) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_source_projection_to_byte(p, 17, total_units + 1, &past) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_source_projection_to_utf16(p, 17, 2, &past) == LITRYN_ERROR_INVALID_ARGUMENT &&
          past == SIZE_MAX);
    printf("projection boundary oracle scalars/EOLs=1024 bytes=%zu retained=%zu visited=%zu\n",
           raw_length, info.storage_bytes, info.visited_bytes);
    litryn_source_projection_destroy(p);
    return true;
}

static bool projection_scaling(void)
{
    const size_t lengths[] = {1, 32, 1024, 32768, 1048576};
    for (size_t row = 0; row < sizeof(lengths) / sizeof(lengths[0]); ++row)
    {
        const size_t n = lengths[row];
        test_allocator_state memory = {0};
        const litryn_allocator allocator = test_allocator_make(&memory);
        void *raw = NULL;
        CHECK(litryn_allocate(allocator, n, 1, &raw) == LITRYN_OK);
        memset(raw, 'a', n);
        litryn_source_projection *p = NULL;
        CHECK(litryn_source_projection_create(allocator, raw, n, 1, 24u * 1024u * 1024u, &p) ==
              LITRYN_OK);
        const litryn_source_projection_info info = litryn_source_projection_get(p);
        CHECK(info.text_bytes == n && info.utf16_length == n && info.boundaries == n + 1 &&
              info.visited_bytes == 2 * n);
        const size_t allocations = memory.attempts;
        const size_t positions[] = {0, n / 3, n / 2, n - 1, n};
        for (size_t i = 0; i < sizeof(positions) / sizeof(positions[0]); ++i)
        {
            size_t mapped = SIZE_MAX;
            CHECK(litryn_source_projection_to_byte(p, 1, positions[i], &mapped) == LITRYN_OK &&
                  mapped == positions[i]);
            CHECK(litryn_source_projection_to_utf16(p, 1, positions[i], &mapped) == LITRYN_OK &&
                  mapped == positions[i]);
        }
        CHECK(memory.attempts == allocations);
        litryn_source_projection_destroy(p);
        for (size_t limit = info.storage_bytes - 1; limit <= info.storage_bytes + 1; ++limit)
        {
            p = NULL;
            const litryn_result r =
                litryn_source_projection_create(allocator, raw, n, 1, limit, &p);
            CHECK(limit < info.storage_bytes ? r == LITRYN_ERROR_LIMIT && !p : r == LITRYN_OK);
            litryn_source_projection_destroy(p);
        }
        printf("projection scale bytes=%zu retained=%zu byte_visits=%zu owner_allocations=3 "
               "query_allocations=0\n",
               n, info.storage_bytes, info.visited_bytes);
        litryn_deallocate(allocator, raw, n, 1);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

int main(void)
{
    return mapping() && failures() && insertion() && projection_patches() &&
                   generated_boundary_oracle() && projection_scaling()
               ? 0
               : 1;
}
