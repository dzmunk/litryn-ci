/* JSON text written and read (src/json.h). */
#include "json.h"
#include "test.h"
#include "utf8.h"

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
    litryn_vector_clear(&out);
    CHECK(litryn_json_without(&w, "\x01\"x\"\x02 of\x01 y\x02", "\x01\x02") == LITRYN_OK);
    CHECK(reads(&out, "\"\\\"x\\\" of y\""));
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

static void read_fails(const char *text, size_t length)
{
    test_allocator_state state = {0};
    litryn_json j;
    CHECK(litryn_json_read(test_allocator_make(&state), text, length, &j) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(state.live_count == 0);
}

/* What is no JSON text is refused whole, wherever it goes wrong. */
static void malformed(void)
{
    static const char *const texts[] = {"",
                                        " ",
                                        "nul",
                                        "nulll",
                                        "True",
                                        "{",
                                        "[",
                                        "}",
                                        "]",
                                        "[1",
                                        "[1,",
                                        "[1,]",
                                        "[,1]",
                                        "[1 2]",
                                        "[1}",
                                        "{\"a\"}",
                                        "{\"a\":}",
                                        "{\"a\":1,}",
                                        "{\"a\" 1}",
                                        "{a:1}",
                                        "{1:2}",
                                        "{\"a\":1]",
                                        "{\"a\":1 \"b\":2}",
                                        "1 2",
                                        "{} {}",
                                        "[]]",
                                        "01",
                                        "-",
                                        "+1",
                                        ".5",
                                        "1.",
                                        "1e",
                                        "1e+",
                                        "0x10",
                                        "\"",
                                        "\"a",
                                        "\"a\\",
                                        "\"a\\\"",
                                        "\"\\x\"",
                                        "\"\\u12\"",
                                        "\"\\u12g4\"",
                                        "\"\\u123",
                                        "\"a\nb\"",
                                        "\"\t\"",
                                        "'a'",
                                        "// a\n1"};
    for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); ++i)
    {
        read_fails(texts[i], strlen(texts[i]));
    }
    read_fails("1\0", 2);
    read_fails("\"\0\"", 3);
    read_fails("\"\\\0\"", 4);
    puts("PASS JSON: what is no JSON text is refused");
}

/* Every kind of value is found by its place, with what it holds and the bytes that write it. */
static void values_read(void)
{
    static const char text[] =
        " {\"id\": -1.5e+3, \"on\":true,\"off\" :false, \"none\":null, \"list\":[1, [2,3], {} "
        ",\"x\"],"
        "\"\\u0069n\":{\"id\":7,\"id\":8}, \"n\":18446744073709551616, \"z\":0 }\r\n\t ";
    test_allocator_state state = {0};
    litryn_json j;
    CHECK(litryn_json_read(test_allocator_make(&state), text, sizeof(text) - 1, &j) == LITRYN_OK);
    const litryn_json_value *v = j.values.data;
    CHECK(litryn_json_kind_of(&j, 0) == LITRYN_JSON_OBJECT && v[0].count == 8);
    CHECK(v[0].after == j.values.length && v[0].start == 1);
    CHECK(text[v[0].start + v[0].length - 1] == '}');
    const size_t id = litryn_json_member(&j, 0, "id");
    CHECK(litryn_json_kind_of(&j, id) == LITRYN_JSON_NUMBER);
    CHECK(v[id].length == 7 && !memcmp(text + v[id].start, "-1.5e+3", 7));
    CHECK(litryn_json_kind_of(&j, litryn_json_member(&j, 0, "on")) == LITRYN_JSON_TRUE);
    CHECK(litryn_json_kind_of(&j, litryn_json_member(&j, 0, "off")) == LITRYN_JSON_FALSE);
    const size_t none = litryn_json_member(&j, 0, "none");
    CHECK(none != LITRYN_JSON_NONE && litryn_json_kind_of(&j, none) == LITRYN_JSON_NULL);
    /* An array's values in turn, each past what the one before holds. */
    const size_t list = litryn_json_member(&j, 0, "list");
    static const litryn_json_kind kinds[] = {LITRYN_JSON_NUMBER, LITRYN_JSON_ARRAY,
                                             LITRYN_JSON_OBJECT, LITRYN_JSON_STRING};
    size_t at = litryn_json_first(&j, list);
    for (size_t i = 0; i < 4; ++i)
    {
        CHECK(at != LITRYN_JSON_NONE && litryn_json_kind_of(&j, at) == kinds[i]);
        at = litryn_json_next(&j, list, at);
    }
    CHECK(at == LITRYN_JSON_NONE && v[list].count == 4);
    /* A name written with an escape is the name it reads as; of two alike the first counts. */
    const size_t in = litryn_json_member(&j, 0, "in");
    size_t whole = 0;
    CHECK(litryn_json_whole(&j, litryn_json_member(&j, in, "id"), &whole) && whole == 7);
    CHECK(!litryn_json_whole(&j, id, &whole) && whole == 7);
    CHECK(!litryn_json_whole(&j, list, &whole));
    CHECK(litryn_json_whole(&j, litryn_json_member(&j, 0, "z"), &whole) && whole == 0);
    CHECK(SIZE_MAX > UINT64_MAX || !litryn_json_whole(&j, litryn_json_member(&j, 0, "n"), &whole));
    /* No value, and one of another kind, hold nothing. */
    CHECK(litryn_json_member(&j, 0, "absent") == LITRYN_JSON_NONE);
    CHECK(litryn_json_member(&j, list, "id") == LITRYN_JSON_NONE);
    CHECK(litryn_json_member(&j, LITRYN_JSON_NONE, "id") == LITRYN_JSON_NONE);
    CHECK(litryn_json_first(&j, 0) == LITRYN_JSON_NONE);
    CHECK(litryn_json_first(&j, LITRYN_JSON_NONE) == LITRYN_JSON_NONE);
    CHECK(litryn_json_kind_of(&j, LITRYN_JSON_NONE) == LITRYN_JSON_NULL);
    CHECK(!litryn_json_is(&j, LITRYN_JSON_NONE, "") && !litryn_json_is(&j, id, "-1.5e+3"));
    CHECK(!litryn_json_whole(&j, LITRYN_JSON_NONE, &whole));
    litryn_json_destroy(&j);
    CHECK(state.live_count == 0);
    puts("PASS JSON: values found by place, name and order");
}

/* `written`, a string in its quotes, reads as `length` bytes of `meant`. */
static void string_reads(const char *written, const char *meant, size_t length)
{
    test_allocator_state state = {0};
    litryn_json j;
    CHECK(litryn_json_read(test_allocator_make(&state), written, strlen(written), &j) == LITRYN_OK);
    litryn_vector out = bytes_of(&state);
    CHECK(litryn_vector_append(&out, "=", 1) == LITRYN_OK);
    CHECK(litryn_json_text(&j, 0, &out) == LITRYN_OK);
    CHECK(out.length == length + 1 && !memcmp((const char *)out.data + 1, meant, length));
    CHECK(length != strlen(meant) || litryn_json_is(&j, 0, meant));
    CHECK(!litryn_json_is(&j, 0, "=") && (!length || !litryn_json_is(&j, 0, "")));
    litryn_vector_destroy(&out);
    litryn_json_destroy(&j);
    CHECK(state.live_count == 0);
}

static void strings_read(void)
{
    string_reads("\"\"", "", 0);
    string_reads("\"plain\"", "plain", 5);
    string_reads("\"a\\\"b\\\\c\\/d\\b\\f\\n\\r\\t\"", "a\"b\\c/d\b\f\n\r\t", 12);
    string_reads("\"\\u0041\\u00e9\\u20AC\"", "A\xc3\xa9\xe2\x82\xac", 6);
    string_reads("\"a\\u0000b\"", "a\0b", 3);
    /* A pair of surrogates is one scalar; one alone, and two in the wrong order, are U+FFFD. */
    string_reads("\"\\ud834\\udd1e\"", "\xf0\x9d\x84\x9e", 4);
    string_reads("\"\\ud834x\"", "\xef\xbf\xbdx", 4);
    string_reads("\"\\ud834\"", "\xef\xbf\xbd", 3);
    string_reads("\"\\udd1e\\ud834\"", "\xef\xbf\xbd\xef\xbf\xbd", 6);
    string_reads("\"\\ud834\\u0041\"",
                 "\xef\xbf\xbd"
                 "A",
                 4);
    string_reads("\"\\ud834\\n\"", "\xef\xbf\xbd\n", 4);
    puts("PASS JSON: strings read, escapes and surrogates with them");
}

/* Values as deep as memory holds, a hundred thousand here, are read, and left unclosed refused,
 * without a call for each. */
static void depth(void)
{
    const size_t deep = 100000;
    test_allocator_state state = {.unfilled = true};
    litryn_vector text = bytes_of(&state);
    for (size_t i = 0; i < deep; ++i)
    {
        CHECK(litryn_vector_append(&text, i % 2 ? "{\"a\":" : "[", i % 2 ? 5 : 1) == LITRYN_OK);
    }
    litryn_json j;
    const litryn_allocator allocator = test_allocator_make(&state);
    CHECK(litryn_json_read(allocator, text.data, text.length, &j) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_vector_append(&text, "0", 1) == LITRYN_OK);
    for (size_t i = deep; i--;)
    {
        CHECK(litryn_vector_append(&text, i % 2 ? "}" : "]", 1) == LITRYN_OK);
    }
    CHECK(litryn_json_read(allocator, text.data, text.length, &j) == LITRYN_OK);
    size_t at = 0;
    for (size_t i = 0; i < deep; ++i)
    {
        at = i % 2 ? litryn_json_member(&j, at, "a") : litryn_json_first(&j, at);
    }
    CHECK(litryn_json_kind_of(&j, at) == LITRYN_JSON_NUMBER);
    litryn_json_destroy(&j);
    litryn_vector_destroy(&text);
    CHECK(state.live_count == 0);
    puts("PASS JSON: depth has no limit but memory");
}

/* Every allocation of a reading and of a writing may fail: it says so and leaves nothing. */
static void allocation_failure(void)
{
    static char text[4000];
    size_t length = 0;
    text[length++] = '[';
    while (length < sizeof(text) - 8)
    {
        length += (size_t)snprintf(text + length, sizeof(text) - length, "\"\\n%zu\",", length);
    }
    text[length - 1] = ']';
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        const litryn_allocator allocator = test_allocator_make(&state);
        litryn_json j = {0};
        litryn_vector out = {0};
        CHECK(litryn_vector_init(&out, allocator, 1, 1) == LITRYN_OK);
        litryn_json_writer w = {.out = &out, .limit = SIZE_MAX};
        litryn_result r = litryn_json_read(allocator, text, length, &j);
        for (size_t at = litryn_json_first(&j, 0); r == LITRYN_OK && at != LITRYN_JSON_NONE;
             at = litryn_json_next(&j, 0, at))
        {
            const size_t before = out.length;
            r = litryn_json_text(&j, at, &out);
            CHECK(r == LITRYN_OK || out.length == before);
        }
        r = r == LITRYN_OK ? litryn_json_put(&w, "%.*s", (int)length, text) : r;
        litryn_vector_destroy(&out);
        litryn_json_destroy(&j);
        CHECK(state.live_count == 0);
        if (r == LITRYN_OK)
        {
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY);
    }
    puts("PASS JSON: every allocation failure reported, nothing left");
}

/* What is written reads back as it was, whatever the bytes: random strings of the bytes that
 * matter, malformed ones as U+FFFD, inside an object and a list. */
static void round_trip(void)
{
    static const unsigned char some[] = {'a',  '"',  '\\', '/',  0,    '\n', 0x1f, 0x7f,
                                         0x80, 0xc3, 0xa9, 0xe2, 0x82, 0xac, 0xf0, 0x9f,
                                         0x98, 0x80, 0xff, 'u',  '{',  '[',  ',',  ':'};
    litryn_u32 seed = 20261225u;
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    litryn_vector out = bytes_of(&state);
    litryn_vector again = bytes_of(&state);
    litryn_vector last = bytes_of(&state);
    size_t kept = 0;
    for (size_t round = 0; round < 20000; ++round)
    {
        unsigned char given[12];
        size_t length = 0;
        seed = seed * 1664525u + 1013904223u;
        const size_t wanted = (seed >> 24) % sizeof(given);
        while (length < wanted)
        {
            seed = seed * 1664525u + 1013904223u;
            given[length++] = some[(seed >> 20) % sizeof(some)];
        }
        litryn_vector_clear(&out);
        litryn_json_writer w = {.out = &out, .limit = SIZE_MAX};
        litryn_json_put(&w, "{\"given\":[%zu,", round);
        litryn_json_string(&w, given, length);
        CHECK(litryn_json_put(&w, "]}") == LITRYN_OK);
        litryn_json j;
        CHECK(litryn_json_read(allocator, out.data, out.length, &j) == LITRYN_OK);
        const size_t list = litryn_json_member(&j, 0, "given");
        const size_t at = litryn_json_next(&j, list, litryn_json_first(&j, list));
        litryn_vector_clear(&again);
        CHECK(litryn_json_text(&j, at, &again) == LITRYN_OK);
        /* Written and read again it is the same; UTF-8 is so from the first time. */
        litryn_vector_clear(&out);
        w = (litryn_json_writer){.out = &out, .limit = SIZE_MAX};
        CHECK(litryn_json_string(&w, again.data, again.length) == LITRYN_OK);
        litryn_json twice;
        CHECK(litryn_json_read(allocator, out.data, out.length, &twice) == LITRYN_OK);
        litryn_vector_clear(&last);
        CHECK(litryn_json_text(&twice, 0, &last) == LITRYN_OK);
        CHECK(last.length == again.length &&
              (!last.length || !memcmp(last.data, again.data, last.length)));
        litryn_utf8_decoder decoder = {.valid = true};
        for (size_t i = 0; i < length && decoder.valid; ++i)
        {
            litryn_utf8_decode_byte(&decoder, given[i]);
        }
        if (decoder.valid && !decoder.need)
        {
            CHECK(again.length == length && (!length || !memcmp(again.data, given, length)));
            ++kept;
        }
        litryn_json_destroy(&twice);
        litryn_json_destroy(&j);
    }
    litryn_vector_destroy(&out);
    litryn_vector_destroy(&again);
    litryn_vector_destroy(&last);
    CHECK(state.live_count == 0 && kept > 1000 && kept < 19000);
    puts("PASS JSON: what is written reads back");
}

int main(void)
{
    strings_written();
    formats_and_limits();
    malformed();
    values_read();
    strings_read();
    depth();
    allocation_failure();
    round_trip();
    return 0;
}
