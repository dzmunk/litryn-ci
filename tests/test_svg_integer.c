#include "test.h"
/* Exercise the writer's integer/signed_integer/append together. No copied writer
 * and no test-only entry point in the production library. */
#include "text_svg_internal.h"
#include <inttypes.h>
#include <stdio.h>

static bool matches(const writer *w, const char *expected)
{
    size_t n = strlen(expected);
    return w->status == LITRYN_OK && w->bytes.length == n && !memcmp(w->bytes.data, expected, n);
}

static bool value(litryn_u64 n, bool is_signed, int64_t signed_value, const char *explicit_text)
{
    unsigned char guard[24];
    memset(guard, 0xa5, sizeof(guard));
    writer w = {.bytes = {.data = guard + 1, .capacity = 21},
                .limits = {.output_bytes = 21, .storage_bytes = 21}};
    char expected[32];
    int length = is_signed ? snprintf(expected, sizeof(expected), "%" PRId64, signed_value)
                           : snprintf(expected, sizeof(expected), "%" PRIu64, n);
    CHECK(length > 0 && length <= 20);
    CHECK((is_signed ? signed_integer(&w, signed_value) : integer(&w, n)) == LITRYN_OK);
    CHECK(matches(&w, expected));
    if (explicit_text)
        CHECK(matches(&w, explicit_text));
    CHECK(guard[0] == 0xa5);
    for (size_t i = w.bytes.length + 1; i < sizeof(guard); ++i)
        CHECK(guard[i] == 0xa5); /* No terminator or write beyond the digits. */
    CHECK(!w.work.peak_bytes);
    return true;
}

static bool digits(void)
{
    CHECK(value(0, false, 0, "0"));
    CHECK(value(UINT32_MAX, false, 0, "4294967295"));
    CHECK(value(UINT64_MAX, false, 0, "18446744073709551615"));
    CHECK(value(UINT64_C(9007199254740993), false, 0, "9007199254740993"));
    for (litryn_u64 i = 0; i < 10; ++i)
        CHECK(value(i, false, 0, NULL));
    for (litryn_u64 p = 1;; p *= 10)
    {
        CHECK(value(p - 1, false, 0, NULL) && value(p, false, 0, NULL) &&
              value(p + 1, false, 0, NULL));
        if (p > UINT64_MAX / 10)
            break;
    }
    for (unsigned bit = 0; bit < 64; ++bit)
    {
        litryn_u64 p = UINT64_C(1) << bit;
        CHECK(value(p - 1, false, 0, NULL) && value(p, false, 0, NULL) &&
              value(p + 1, false, 0, NULL));
    }
    litryn_u64 random = UINT64_C(0x9e3779b97f4a7c15);
    for (size_t i = 0; i < 4096; ++i)
    {
        random ^= random << 13;
        random ^= random >> 7;
        random ^= random << 17;
        CHECK(value(random, false, 0, NULL));
    }
    CHECK(value(0, true, 0, "0") && value(0, true, -1, "-1"));
    CHECK(value(0, true, INT64_MIN, "-9223372036854775808"));
    CHECK(value(0, true, INT64_MAX, "9223372036854775807"));
    /* Negative controls for the same exact byte/length predicate. */
    char bad[] = "00";
    writer w = {.bytes = {.data = bad, .length = 2}};
    CHECK(!matches(&w, "0"));
    w.bytes.length = 1;
    bad[0] = ':';
    CHECK(!matches(&w, "0"));
    return true;
}

static bool bounds(void)
{
    for (unsigned signed_case = 0; signed_case < 2; ++signed_case)
    {
        for (unsigned kind = 0; kind < 4; ++kind)
        {
            test_allocator_state m = {0};
            writer w = {
                .bytes = {.allocator = test_allocator_make(&m), .element_size = 1, .alignment = 1},
                .limits = {.output_bytes = 20, .storage_bytes = 40}};
            if (kind == 1)
                w.limits.output_bytes = 19;
            if (kind == 2)
                w.limits.storage_bytes = 19;
            if (kind == 3)
                m.fail_on_attempt = 1;
            litryn_result r = signed_case ? signed_integer(&w, INT64_MIN) : integer(&w, UINT64_MAX);
            CHECK(r == (kind == 0   ? LITRYN_OK
                        : kind == 3 ? LITRYN_ERROR_OUT_OF_MEMORY
                                    : LITRYN_ERROR_LIMIT));
            if (!kind)
                CHECK(matches(&w, signed_case ? "-9223372036854775808" : "18446744073709551615"));
            else
            {
                CHECK(w.status == r && w.bytes.length == (kind == 1 && signed_case ? 1 : 0));
                if (w.bytes.length)
                    CHECK(((char *)w.bytes.data)[0] == '-');
                size_t attempts = m.attempts;
                CHECK(integer(&w, 0) == r && signed_integer(&w, -1) == r && m.attempts == attempts);
            }
            litryn_vector_destroy(&w.bytes);
            CHECK(!m.live_count && !m.metadata_error);
        }
    }
    for (unsigned kind = 0; kind < 4; ++kind)
    {
        test_allocator_state m = {0};
        writer w = {
            .bytes = {.allocator = test_allocator_make(&m), .element_size = 1, .alignment = 1},
            .limits = {.output_bytes = 512, .storage_bytes = 768}};
        char prefix[255];
        memset(prefix, 'x', sizeof(prefix));
        CHECK(litryn_text_svg_append(&w, prefix, sizeof(prefix)) == LITRYN_OK && m.attempts == 1 &&
              w.bytes.capacity == 256 && w.work.peak_bytes == 256);
        if (kind == 1)
            w.limits.storage_bytes = 767;
        if (kind == 2)
            m.fail_on_attempt = 2;
        if (kind == 3)
            w.status = LITRYN_ERROR_INVALID_ARGUMENT;
        litryn_result r = integer(&w, UINT64_MAX);
        CHECK(r == (kind == 0   ? LITRYN_OK
                    : kind == 1 ? LITRYN_ERROR_LIMIT
                    : kind == 2 ? LITRYN_ERROR_OUT_OF_MEMORY
                                : LITRYN_ERROR_INVALID_ARGUMENT));
        CHECK(!memcmp(w.bytes.data, prefix, sizeof(prefix)));
        CHECK(w.bytes.length == (kind == 0 ? 275 : 255));
        CHECK(m.attempts == (kind == 0 || kind == 2 ? 2 : 1));
        CHECK(w.work.peak_bytes == (kind == 0 || kind == 2 ? 768 : 256));
        if (!kind)
            CHECK(!memcmp((char *)w.bytes.data + 255, "18446744073709551615", 20));
        litryn_vector_destroy(&w.bytes);
        CHECK(!m.live_count && !m.metadata_error);
    }
    return true;
}

int main(void)
{
    return digits() && bounds() ? 0 : 1;
}
