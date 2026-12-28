/* JSON text written (src/json.h). */
#include "json.h"
#include "test.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Whether the bytes written are exactly `text`. */
static bool reads(const litryn_vector *out, const char *text)
{
    return out->length == strlen(text) && !memcmp(out->data, text, out->length);
}

static litryn_vector bytes_of(test_allocator_state *state)
{
    litryn_vector out = {0};
    CHECK(litryn_vector_init(&out, test_allocator_make(state), 1, 1) == LITRYN_OK);
    return out;
}

/* A string's quote, backslash and control bytes are escaped, its other bytes stand as they are,
 * and a run of bytes no UTF-8 holds is one U+FFFD, so what is written is always UTF-8. */
static void strings_written(void)
{
    test_allocator_state state = {0};
    litryn_vector out = bytes_of(&state);
    litryn_json_writer w = {.out = &out, .limit = SIZE_MAX};
    static const char control[] = "a\"b\\c\n\t\x01\x1f\x7f";
    CHECK(litryn_json_string(&w, control, sizeof(control) - 1) == LITRYN_OK);
    CHECK(reads(&out, "\"a\\\"b\\\\c\\u000a\\u0009\\u0001\\u001f\x7f\""));
    litryn_vector_clear(&out);
    CHECK(litryn_json_quoted(&w, "Zürich \xe2\x82\xac \xf0\x9d\x84\x9e") == LITRYN_OK);
    CHECK(reads(&out, "\"Zürich \xe2\x82\xac \xf0\x9d\x84\x9e\""));
    litryn_vector_clear(&out);
    /* A byte alone, two in a row, a scalar cut short at the end, a surrogate, one too large. */
    CHECK(litryn_json_quoted(&w, "a\xff"
                                 "b\x80\x80"
                                 "c\xed\xa0\x80"
                                 "d\xf4\x90\x80\x80"
                                 "e\xe2\x82") == LITRYN_OK);
    CHECK(reads(&out, "\"a\xef\xbf\xbd"
                      "b\xef\xbf\xbd"
                      "c\xef\xbf\xbd"
                      "d\xef\xbf\xbd"
                      "e\xef\xbf\xbd\""));
    litryn_vector_clear(&out);
    static const char zero[] = {'a', 0, 'b'};
    CHECK(litryn_json_part(&w, zero, sizeof(zero)) == LITRYN_OK && reads(&out, "a\\u0000b"));
    litryn_vector_clear(&out);
    CHECK(litryn_json_part(&w, "", 0) == LITRYN_OK && out.length == 0);
    CHECK(litryn_json_quoted(&w, "") == LITRYN_OK && reads(&out, "\"\""));
    litryn_vector_destroy(&out);
    CHECK(state.live_count == 0);
    puts("PASS JSON: strings escaped, malformed bytes as U+FFFD");
}

/* What a format spells stands whole at every length round the writer's own buffer, and a limit
 * holds to the byte: what passes it is not written, nor anything after it. */
static void formats_and_limits(void)
{
    static char long_text[5001];
    memset(long_text, 'x', sizeof(long_text) - 1);
    static const int lengths[] = {0, 1, 254, 255, 256, 257, 5000};
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); ++i)
    {
        const size_t whole = (size_t)lengths[i] + 4;
        for (int room = 0; room < 3; ++room)
        {
            /* One byte short of it, just room for it, and no limit. */
            test_allocator_state state = {0};
            litryn_vector out = bytes_of(&state);
            litryn_json_writer w = {.out = &out,
                                    .limit = room == 0   ? whole - 1
                                             : room == 1 ? whole
                                                         : SIZE_MAX};
            const litryn_result r =
                litryn_json_put(&w, "%.*s=%d;", lengths[i], long_text, lengths[i] % 10 + 10);
            CHECK(r == (room ? LITRYN_OK : LITRYN_ERROR_LIMIT) && w.status == r);
            CHECK(out.length == (room ? whole : 0));
            if (room)
            {
                CHECK(!memcmp(out.data, long_text, (size_t)lengths[i]));
                CHECK(((const char *)out.data)[whole - 1] == ';');
            }
            /* The first failure stands. */
            CHECK(litryn_json_bytes(&w, "", 0) == r);
            CHECK(litryn_json_quoted(&w, "") == (room == 2 ? LITRYN_OK : LITRYN_ERROR_LIMIT));
            CHECK(out.length == (room == 0 ? 0 : room == 1 ? whole : whole + 2));
            litryn_vector_destroy(&out);
            CHECK(state.live_count == 0);
        }
    }
    puts("PASS JSON: formats of every length whole, limits exact, the first failure stands");
}

/* Every allocation of a writing may fail: it says so, and what was written before stays. */
static void allocation_failure(void)
{
    static char text[4000];
    memset(text, '"', sizeof(text) - 1);
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        litryn_vector out = bytes_of(&state);
        litryn_json_writer w = {.out = &out, .limit = SIZE_MAX};
        litryn_json_put(&w, "{\"long\":\"%s\"", text);
        litryn_json_quoted(&w, text);
        const litryn_result r = litryn_json_put(&w, "}");
        const size_t whole = 9 + (sizeof(text) - 1) + 1 + 2 * (sizeof(text) - 1) + 2 + 1;
        CHECK(r == LITRYN_OK ? out.length == whole : out.length < whole);
        CHECK(!out.length || ((const char *)out.data)[0] == '{');
        litryn_vector_destroy(&out);
        CHECK(state.live_count == 0);
        if (r == LITRYN_OK)
        {
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY);
    }
    puts("PASS JSON: every allocation failure reported, what was written before stays");
}

int main(void)
{
    strings_written();
    formats_and_limits();
    allocation_failure();
    return 0;
}
