#include "test.h"

#include <string.h>

#include "litryn/lexer.h"

typedef struct expected_token
{
    litryn_token_kind kind;
    size_t length;
    unsigned char punctuation;
} expected_token;

static bool tokens_equal(litryn_token a, litryn_token b)
{
    return a.kind == b.kind && a.start == b.start && a.length == b.length &&
           a.punctuation == b.punctuation;
}

static bool coverage(const litryn_source *source, const litryn_token_stream *stream,
                     const unsigned char *expected, size_t length)
{
    void *allocation = NULL;
    unsigned char *reconstructed;
    size_t next = 0;
    const litryn_u64 revision = litryn_source_revision(source);
    CHECK(litryn_source_length(source) == length);
    CHECK(litryn_token_stream_source_length(stream) == length);
    CHECK(litryn_token_stream_source_revision(stream) == revision);
    CHECK(length <= SIZE_MAX - 2);
    CHECK(litryn_allocate(litryn_allocator_system(), length + 2, 1, &allocation) == LITRYN_OK);
    reconstructed = allocation;
    memset(reconstructed, 0xa5, length + 2);
    CHECK(litryn_token_stream_count(stream) <= length);
    for (size_t i = 0; i < litryn_token_stream_count(stream); ++i)
    {
        litryn_token token;
        CHECK(litryn_token_stream_get(stream, i, &token) == LITRYN_OK);
        CHECK(token.start == next && token.length != 0);
        CHECK(token.length <= length - next);
        CHECK(token.kind >= LITRYN_TOKEN_TEXT && token.kind <= LITRYN_TOKEN_LINE_COMMENT_CANDIDATE);
        CHECK(strcmp(litryn_token_kind_name(token.kind), "UNKNOWN_TOKEN_KIND") != 0);
        if (token.kind == LITRYN_TOKEN_PUNCTUATION)
        {
            for (size_t j = 0; j < token.length; ++j)
            {
                CHECK(expected[next + j] == token.punctuation);
            }
        }
        else
        {
            CHECK(token.punctuation == 0);
        }
        CHECK(litryn_source_copy(source, revision, token.start, token.length,
                                 reconstructed + 1 + next) == LITRYN_OK);
        next += token.length;
    }
    CHECK(next == length);
    CHECK(reconstructed[0] == 0xa5 && reconstructed[length + 1] == 0xa5);
    CHECK(length == 0 || memcmp(reconstructed + 1, expected, length) == 0);
    litryn_deallocate(litryn_allocator_system(), allocation, length + 2, 1);
    return true;
}

static bool equal_streams(const litryn_token_stream *a, const litryn_token_stream *b)
{
    CHECK(litryn_token_stream_count(a) == litryn_token_stream_count(b));
    CHECK(litryn_token_stream_source_length(a) == litryn_token_stream_source_length(b));
    for (size_t i = 0; i < litryn_token_stream_count(a); ++i)
    {
        litryn_token left;
        litryn_token right;
        CHECK(litryn_token_stream_get(a, i, &left) == LITRYN_OK);
        CHECK(litryn_token_stream_get(b, i, &right) == LITRYN_OK);
        CHECK(tokens_equal(left, right));
    }
    return true;
}

static bool lex_case(const unsigned char *bytes, size_t length, const expected_token *expected,
                     size_t count)
{
    litryn_source *source = NULL;
    litryn_token_stream *stream = NULL;
    CHECK(litryn_source_create(litryn_allocator_system(), bytes, length, &source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &stream) == LITRYN_OK);
    CHECK(litryn_token_stream_source_revision(stream) == 0);
    CHECK(litryn_token_stream_count(stream) == 0 && litryn_token_stream_source_length(stream) == 0);
    CHECK(litryn_token_stream_lex(stream, source, 1) == LITRYN_OK);
    CHECK(coverage(source, stream, bytes, length));
    CHECK(litryn_token_stream_count(stream) == count);
    for (size_t i = 0; i < count; ++i)
    {
        litryn_token token;
        CHECK(litryn_token_stream_get(stream, i, &token) == LITRYN_OK);
        CHECK(token.kind == expected[i].kind);
        CHECK(token.length == expected[i].length);
        CHECK(token.punctuation == expected[i].punctuation);
    }
    litryn_token_stream_destroy(stream);
    litryn_source_destroy(source);
    return true;
}

#define T(kind, length) {LITRYN_TOKEN_##kind, length, 0}
#define P(byte, length) {LITRYN_TOKEN_PUNCTUATION, length, byte}
#define EXPECT(input, ...) \
    do \
    { \
        const unsigned char bytes_[] = input; \
        const expected_token tokens_[] = {__VA_ARGS__}; \
        CHECK( \
            lex_case(bytes_, sizeof(bytes_) - 1, tokens_, sizeof(tokens_) / sizeof(tokens_[0]))); \
    } while (0)
#define ONE(input, kind) EXPECT(input, T(kind, sizeof(input) - 1))

static bool lexical_forms(void)
{
    CHECK(lex_case(NULL, 0, NULL, 0));
    EXPECT("hello world", T(TEXT, 5), T(HORIZONTAL_WHITESPACE, 1), T(TEXT, 5));
    ONE("path/to/file", TEXT);
    ONE("H\xc3\xa9\xe4\xb8\x96\xf0\x9f\x98\x80", TEXT);
    ONE("\xef\xbb\xbf"
        "prose",
        TEXT);
    ONE("\xc0\xaf\x80\xff\xe2\x82", TEXT);
    ONE("a\0b", TEXT);
    ONE("#unreserved", TEXT);
    ONE("==``$$>", TEXT);
    EXPECT("**", P('*', 1), P('*', 1));
    EXPECT("\\*", T(ESCAPE_CANDIDATE, 2));
    EXPECT("()[]{},:.*-%", P('(', 1), P(')', 1), P('[', 1), P(']', 1), P('{', 1), P('}', 1),
           P(',', 1), P(':', 1), P('.', 1), P('*', 1), P('-', 1), P('%', 1));
    ONE("\v\f", TEXT);
    ONE("\t  \t", HORIZONTAL_WHITESPACE);
    EXPECT("\n\r\n\r\n\n\r", T(NEWLINE, 1), T(NEWLINE, 2), T(NEWLINE, 2), T(NEWLINE, 1),
           T(NEWLINE, 1));
    EXPECT("\r\r\n", T(NEWLINE, 1), T(NEWLINE, 2));
    EXPECT("\\figure", P('\\', 1), T(IDENTIFIER, 6));
    EXPECT("\\cross-reference", P('\\', 1), T(IDENTIFIER, 15));
    /* A name holds no underscore, and a hyphen continues it only before a letter or digit. */
    EXPECT("\\my_component", P('\\', 1), T(IDENTIFIER, 2), T(TEXT, 10));
    EXPECT("\\col-1", P('\\', 1), T(IDENTIFIER, 5));
    EXPECT("\\a-", P('\\', 1), T(IDENTIFIER, 1), P('-', 1));
    EXPECT("\\a-(", P('\\', 1), T(IDENTIFIER, 1), P('-', 1), P('(', 1));
    EXPECT("\\_A-9", T(ESCAPE_CANDIDATE, 2), T(TEXT, 1), P('-', 1), T(NUMERIC_CANDIDATE, 1));
    EXPECT("\\Figure", P('\\', 1), T(IDENTIFIER, 6));
    EXPECT("\\figure(", P('\\', 1), T(IDENTIFIER, 6), P('(', 1));
    EXPECT("\\ figure", T(ESCAPE_CANDIDATE, 2), T(TEXT, 6));
    EXPECT("\\9x", T(ESCAPE_CANDIDATE, 2), T(TEXT, 1));
    EXPECT("\\@name", T(ESCAPE_CANDIDATE, 2), T(TEXT, 4));
    EXPECT("\\\xc3\xa9", T(ESCAPE_CANDIDATE, 2), T(TEXT, 1));
    EXPECT("\\foo\xc3\xa9", P('\\', 1), T(IDENTIFIER, 3), T(TEXT, 2));
    ONE("@figure", TEXT);
    EXPECT("@_A-9", T(TEXT, 3), P('-', 1), T(NUMERIC_CANDIDATE, 1));
    EXPECT("smith2026", T(TEXT, 5), T(NUMERIC_CANDIDATE, 4));
    EXPECT("(hello)", P('(', 1), T(TEXT, 5), P(')', 1));
    EXPECT("***==``$$", P('*', 1), P('*', 1), P('*', 1), T(TEXT, 6));
    ONE("-->>%%@@..", LINE_COMMENT_CANDIDATE);
    EXPECT("== title\n**unfinished", T(TEXT, 2), T(HORIZONTAL_WHITESPACE, 1), T(TEXT, 5),
           T(NEWLINE, 1), P('*', 1), P('*', 1), T(TEXT, 10));
    ONE("\"hello\"", STRING_CANDIDATE);
    ONE("\"quote: \\\"hello\\\"\"", STRING_CANDIDATE);
    ONE("\"backslash: \\\\\"", STRING_CANDIDATE);
    ONE("\"\\\\\"", STRING_CANDIDATE);
    ONE("\"\\\"", UNTERMINATED_STRING);
    ONE("\"// not /* comment */\"", STRING_CANDIDATE);
    ONE("\"line\r\nbreak\"", STRING_CANDIDATE);
    ONE("\"", UNTERMINATED_STRING);
    ONE("\"unterminated\n@[]", UNTERMINATED_STRING);
    ONE("\"abc\\", UNTERMINATED_STRING);
    ONE("\"\0\xff\"", STRING_CANDIDATE);
    ONE("\\", ESCAPE_CANDIDATE);
    EXPECT("\\q", P('\\', 1), T(IDENTIFIER, 1));
    EXPECT("\\@name", T(ESCAPE_CANDIDATE, 2), T(TEXT, 4));
    EXPECT("\\\r\n", T(ESCAPE_CANDIDATE, 2), T(NEWLINE, 1));
    EXPECT("-- hi\r\nx", T(LINE_COMMENT_CANDIDATE, 5), T(NEWLINE, 2), T(TEXT, 1));
    EXPECT("--\r", T(LINE_COMMENT_CANDIDATE, 2), T(NEWLINE, 1));
    ONE("--", LINE_COMMENT_CANDIDATE);
    ONE("--\"\\\0\xff", LINE_COMMENT_CANDIDATE);
    /* LANGUAGE_12 §2: brackets after -- open no long comment; it ends with its line. */
    ONE("--[[]]", LINE_COMMENT_CANDIDATE);
    EXPECT("--[[a\r\nb]]", T(LINE_COMMENT_CANDIDATE, 5), T(NEWLINE, 2), T(TEXT, 1), P(']', 1),
           P(']', 1));
    ONE("--[==[a]=]b]==]", LINE_COMMENT_CANDIDATE);
    ONE("--[[", LINE_COMMENT_CANDIDATE);
    ONE("--[=", LINE_COMMENT_CANDIDATE);
    ONE("-- [[note", LINE_COMMENT_CANDIDATE);
    ONE("--[[a--[[b]]c]]", LINE_COMMENT_CANDIDATE);
    /* A comment opens only at a line prefix; mid-line -- is punctuation. */
    EXPECT("\\thing--note", P('\\', 1), T(IDENTIFIER, 5), P('-', 1), P('-', 1), T(TEXT, 4));
    EXPECT("a --b", T(TEXT, 1), T(HORIZONTAL_WHITESPACE, 1), P('-', 1), P('-', 1), T(TEXT, 1));
    EXPECT(" \t-- x", T(HORIZONTAL_WHITESPACE, 2), T(LINE_COMMENT_CANDIDATE, 4));
    EXPECT("x\n--y", T(TEXT, 1), T(NEWLINE, 1), T(LINE_COMMENT_CANDIDATE, 3));
    EXPECT("x\r--y", T(TEXT, 1), T(NEWLINE, 1), T(LINE_COMMENT_CANDIDATE, 3));
    ONE("--[[a]]--b", LINE_COMMENT_CANDIDATE);
    EXPECT("\xef\xbb\xbf-- x", T(TEXT, 3), T(LINE_COMMENT_CANDIDATE, 4));
    EXPECT("\xef\xbb-- x", T(TEXT, 2), P('-', 1), P('-', 1), T(HORIZONTAL_WHITESPACE, 1),
           T(TEXT, 1));
    EXPECT("a\xef\xbb\xbf--", T(TEXT, 4), P('-', 1), P('-', 1));
    ONE("//", TEXT);
    EXPECT("/*x*/", T(TEXT, 1), P('*', 1), T(TEXT, 1), P('*', 1), T(TEXT, 1));
    EXPECT("https://example.com", T(TEXT, 5), P(':', 1), T(TEXT, 9), P('.', 1), T(TEXT, 3));
    EXPECT("1 1.0 01 1e3", T(NUMERIC_CANDIDATE, 1), T(HORIZONTAL_WHITESPACE, 1),
           T(NUMERIC_CANDIDATE, 1), P('.', 1), T(NUMERIC_CANDIDATE, 1), T(HORIZONTAL_WHITESPACE, 1),
           T(NUMERIC_CANDIDATE, 2), T(HORIZONTAL_WHITESPACE, 1), T(NUMERIC_CANDIDATE, 1),
           T(TEXT, 1), T(NUMERIC_CANDIDATE, 1));
    EXPECT("12pt", T(NUMERIC_CANDIDATE, 2), T(TEXT, 2));
    EXPECT("2.5cm", T(NUMERIC_CANDIDATE, 1), P('.', 1), T(NUMERIC_CANDIDATE, 1), T(TEXT, 2));
    EXPECT("70%", T(NUMERIC_CANDIDATE, 2), P('%', 1));
    EXPECT("1.2em", T(NUMERIC_CANDIDATE, 1), P('.', 1), T(NUMERIC_CANDIDATE, 1), T(TEXT, 2));
    EXPECT("true false none auto", T(TEXT, 4), T(HORIZONTAL_WHITESPACE, 1), T(TEXT, 5),
           T(HORIZONTAL_WHITESPACE, 1), T(TEXT, 4), T(HORIZONTAL_WHITESPACE, 1), T(TEXT, 4));
    {
        const unsigned char punctuation[] = "()[]{},:.*- %";
        const unsigned char escaped[] = "@*[]\\$\0\xff\n";
        unsigned char high[128];
        const expected_token text = T(TEXT, sizeof(high));
        for (size_t i = 0; i < sizeof(punctuation) - 1; ++i)
        {
            if (punctuation[i] != ' ')
            {
                const expected_token token = P(punctuation[i], 1);
                CHECK(lex_case(punctuation + i, 1, &token, 1));
            }
        }
        for (size_t i = 0; i < sizeof(escaped) - 1; ++i)
        {
            const unsigned char bytes[] = {'\\', escaped[i]};
            const expected_token token = T(ESCAPE_CANDIDATE, 2);
            CHECK(lex_case(bytes, sizeof(bytes), &token, 1));
        }
        for (size_t i = 0; i < sizeof(high); ++i)
        {
            high[i] = (unsigned char)(128 + i);
        }
        CHECK(lex_case(high, sizeof(high), &text, 1));
    }
    return true;
}

#undef ONE
#undef EXPECT
#undef P
#undef T

static litryn_u32 random_next(litryn_u32 *state)
{
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

/* Build in reverse logical order by prepending chunks. The append-buffer order
 * then runs opposite to logical order, preventing adjacent chunk coalescing.
 * Use only the public source API, not private piece descriptors. */
static bool fragmented_source(const unsigned char *bytes, size_t length, size_t maximum_chunk,
                              litryn_u32 *random, litryn_source **out_source)
{
    litryn_source *source = NULL;
    CHECK(litryn_source_create(litryn_allocator_system(), NULL, 0, &source) == LITRYN_OK);
    while (length != 0)
    {
        size_t take = 1 + (size_t)random_next(random) % maximum_chunk;
        if (take > length)
        {
            take = length;
        }
        {
            const litryn_source_edit edit = {0, 0, bytes + length - take, take};
            CHECK(litryn_source_apply(source, litryn_source_revision(source), &edit, 1) ==
                  LITRYN_OK);
        }
        length -= take;
    }
    *out_source = source;
    return true;
}

static litryn_result count_span(void *user, const unsigned char *bytes, size_t length)
{
    size_t *count = user;
    (void)bytes;
    (void)length;
    ++*count;
    return LITRYN_OK;
}

static bool compare_fragmentation(const unsigned char *bytes, size_t length,
                                  const litryn_source *fragmented,
                                  const litryn_token_stream *baseline)
{
    litryn_token_stream *stream = NULL;
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &stream) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(stream, fragmented, litryn_source_revision(fragmented)) ==
          LITRYN_OK);
    CHECK(coverage(fragmented, stream, bytes, length));
    CHECK(equal_streams(baseline, stream));
    litryn_token_stream_destroy(stream);
    return true;
}

static bool fragmentation_invariance(void)
{
    const unsigned char corpus[] =
        "@cross-reference(12pt, x: [**rich**])\r\n"
        "-- candidate\r--[[a--[[b]] tail ]]\n--[==[wrong ]=] close ]==]\n"
        "\"escaped: \\\" and \\\\ and //\"\r\n"
        "*** === ```` $$ \\@ \xef\xbb\xbf\xc3\xa9\xf0\x9f\x98\x80\0\xff/\r\n"
        "https://example.com\n@";
    const size_t length = sizeof(corpus) - 1;
    litryn_u32 random = UINT32_C(0x85ebca6b);
    litryn_source *flat = NULL;
    litryn_token_stream *baseline = NULL;
    CHECK(litryn_source_create(litryn_allocator_system(), corpus, length, &flat) == LITRYN_OK);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &baseline) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(baseline, flat, 1) == LITRYN_OK);
    CHECK(coverage(flat, baseline, corpus, length));
    /* Every split position exercises boundary independence, including each
     * delimiter byte, escape, UTF-8 byte, and CRLF pair. */
    for (size_t split = 1; split < length; ++split)
    {
        litryn_source *source = NULL;
        const litryn_source_edit append = {split, 0, corpus + split, length - split};
        CHECK(litryn_source_create(litryn_allocator_system(), corpus, split, &source) == LITRYN_OK);
        CHECK(litryn_source_apply(source, 1, &append, 1) == LITRYN_OK);
        CHECK(compare_fragmentation(corpus, length, source, baseline));
        litryn_source_destroy(source);
    }
    for (size_t maximum_chunk = 1; maximum_chunk <= 24; ++maximum_chunk)
    {
        litryn_source *source = NULL;
        size_t spans = 0;
        CHECK(fragmented_source(corpus, length, maximum_chunk, &random, &source));
        CHECK(litryn_source_visit(source, litryn_source_revision(source), 0, length, count_span,
                                  &spans) == LITRYN_OK);
        if (maximum_chunk == 1)
        {
            CHECK(spans == length); /* Verify the test actually split every byte. */
        }
        CHECK(compare_fragmentation(corpus, length, source, baseline));
        litryn_source_destroy(source);
    }
    /* Every prefix also tests EOF while a lexical form is incomplete, with a
     * boundary at every byte rather than just between complete forms. */
    for (size_t prefix = 0; prefix <= length; ++prefix)
    {
        litryn_source *source = NULL;
        litryn_source *prefix_flat = NULL;
        CHECK(litryn_source_create(litryn_allocator_system(), corpus, prefix, &prefix_flat) ==
              LITRYN_OK);
        CHECK(litryn_token_stream_lex(baseline, prefix_flat, 1) == LITRYN_OK);
        CHECK(coverage(prefix_flat, baseline, corpus, prefix));
        CHECK(fragmented_source(corpus, prefix, 1, &random, &source));
        CHECK(compare_fragmentation(corpus, prefix, source, baseline));
        litryn_source_destroy(source);
        litryn_source_destroy(prefix_flat);
    }
    litryn_token_stream_destroy(baseline);
    litryn_source_destroy(flat);
    return true;
}

static bool editing_and_arguments(void)
{
    litryn_source *source = NULL;
    litryn_token_stream *stream = NULL;
    const litryn_token sentinel = {LITRYN_TOKEN_TEXT, 0, 123, 456};
    litryn_token token = sentinel;
    CHECK(litryn_token_stream_count(NULL) == 0);
    CHECK(litryn_token_stream_source_length(NULL) == 0);
    CHECK(litryn_token_stream_source_revision(NULL) == 0);
    CHECK(strcmp(litryn_token_kind_name((litryn_token_kind)999), "UNKNOWN_TOKEN_KIND") == 0);
    litryn_token_stream_destroy(NULL);
    CHECK(litryn_source_create(litryn_allocator_system(), "\\foo", 4, &source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &stream) == LITRYN_OK);
    CHECK(litryn_token_stream_get(stream, 0, &token) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(tokens_equal(token, sentinel));
    CHECK(litryn_token_stream_get(NULL, 0, &token) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(tokens_equal(token, sentinel));
    CHECK(litryn_token_stream_lex(NULL, source, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_token_stream_lex(stream, source, 1) == LITRYN_OK);
    CHECK(coverage(source, stream, (const unsigned char *)"\\foo", 4));
    CHECK(litryn_token_stream_get(stream, 2, &token) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(tokens_equal(token, sentinel));
    CHECK(litryn_token_stream_get(stream, SIZE_MAX, &token) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(tokens_equal(token, sentinel));
    CHECK(litryn_token_stream_get(stream, 0, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_token_stream_lex(stream, NULL, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(coverage(source, stream, (const unsigned char *)"\\foo", 4));
    CHECK(litryn_token_stream_lex(stream, source, 0) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(coverage(source, stream, (const unsigned char *)"\\foo", 4));
    {
        const litryn_source_edit noop = {1, 3, "foo", 3};
        const litryn_source_edit change = {1, 3, "bar{\r\n", 6};
        litryn_token previous[2];
        CHECK(litryn_token_stream_get(stream, 0, &previous[0]) == LITRYN_OK);
        CHECK(litryn_token_stream_get(stream, 1, &previous[1]) == LITRYN_OK);
        CHECK(litryn_source_apply(source, 1, &noop, 1) == LITRYN_OK);
        CHECK(coverage(source, stream, (const unsigned char *)"\\foo", 4));
        CHECK(litryn_source_apply(source, 1, &change, 1) == LITRYN_OK);
        CHECK(litryn_source_revision(source) == 2);
        CHECK(litryn_token_stream_source_revision(stream) == 1);
        CHECK(litryn_token_stream_lex(stream, source, 1) == LITRYN_ERROR_REVISION_MISMATCH);
        CHECK(litryn_token_stream_source_revision(stream) == 1 &&
              litryn_token_stream_count(stream) == 2);
        CHECK(litryn_token_stream_source_length(stream) == 4);
        for (size_t i = 0; i < 2; ++i)
        {
            CHECK(litryn_token_stream_get(stream, i, &token) == LITRYN_OK);
            CHECK(tokens_equal(token, previous[i]));
        }
        CHECK(litryn_token_stream_lex(stream, source, 2) == LITRYN_OK);
        CHECK(coverage(source, stream, (const unsigned char *)"\\bar{\r\n", 7));
    }
    /* Stream metadata survives destruction; no source pointers are needed. */
    litryn_source_destroy(source);
    CHECK(litryn_token_stream_source_revision(stream) == 2);
    CHECK(litryn_token_stream_get(stream, 1, &token) == LITRYN_OK);
    CHECK(token.kind == LITRYN_TOKEN_IDENTIFIER && token.start == 1 && token.length == 3);
    CHECK(litryn_source_create(litryn_allocator_system(), NULL, 0, &source) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(stream, source, 1) == LITRYN_OK);
    CHECK(coverage(source, stream, NULL, 0));
    litryn_source_destroy(source);
    litryn_token_stream_destroy(stream);
    return true;
}

static bool allocation_failures(void)
{
    test_allocator_state creation = {0};
    litryn_token_stream *sentinel = NULL;
    litryn_token_stream *stream;
    litryn_source *old_source = NULL;
    litryn_source *new_source = NULL;
    unsigned char replacement[1024];
    litryn_u32 random = UINT32_C(0xc2b2ae35);
    bool succeeded = false;
    size_t failures = 0;
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &sentinel) == LITRYN_OK);
    stream = sentinel;
    creation.fail = true;
    CHECK(litryn_token_stream_create(test_allocator_make(&creation), &stream) ==
          LITRYN_ERROR_OUT_OF_MEMORY);
    CHECK(stream == sentinel && creation.live_count == 0 && !creation.metadata_error);
    CHECK(litryn_token_stream_create((litryn_allocator){0}, &stream) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(stream == sentinel);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), NULL) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_token_stream_destroy(sentinel);
    CHECK(litryn_source_create(litryn_allocator_system(), "old text", 8, &old_source) == LITRYN_OK);
    for (size_t i = 0; i < sizeof(replacement); ++i)
    {
        replacement[i] = i % 2 == 0 ? '(' : ')'; /* Forces many non-coalescing tokens. */
    }
    CHECK(fragmented_source(replacement, sizeof(replacement), 13, &random, &new_source));
    /* Fail every growth allocation while replacing an existing valid stream.
     * EOF-only emission is exercised separately below. Staging never publishes. */
    for (size_t fail = 1; fail <= 32; ++fail)
    {
        test_allocator_state state = {0};
        size_t live;
        litryn_result result;
        CHECK(litryn_token_stream_create(test_allocator_make(&state), &stream) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(stream, old_source, 1) == LITRYN_OK);
        live = state.live_count;
        state.fail_on_attempt = state.attempts + fail;
        result = litryn_token_stream_lex(stream, new_source, litryn_source_revision(new_source));
        if (result == LITRYN_OK)
        {
            CHECK(coverage(new_source, stream, replacement, sizeof(replacement)));
            succeeded = true;
        }
        else
        {
            CHECK(result == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(state.live_count == live && !state.metadata_error);
            CHECK(coverage(old_source, stream, (const unsigned char *)"old text", 8));
            {
                const expected_token old[] = {{LITRYN_TOKEN_TEXT, 3, 0},
                                              {LITRYN_TOKEN_HORIZONTAL_WHITESPACE, 1, 0},
                                              {LITRYN_TOKEN_TEXT, 4, 0}};
                CHECK(litryn_token_stream_count(stream) == 3);
                for (size_t i = 0; i < 3; ++i)
                {
                    litryn_token token;
                    CHECK(litryn_token_stream_get(stream, i, &token) == LITRYN_OK);
                    CHECK(token.kind == old[i].kind && token.length == old[i].length);
                }
            }
            ++failures;
            state.fail_on_attempt = 0;
            CHECK(litryn_token_stream_lex(stream, new_source, litryn_source_revision(new_source)) ==
                  LITRYN_OK);
            CHECK(coverage(new_source, stream, replacement, sizeof(replacement)));
        }
        litryn_token_stream_destroy(stream);
        CHECK(state.live_count == 0 && state.allocations == state.deallocations);
        CHECK(!state.metadata_error);
        if (succeeded)
        {
            break;
        }
    }
    CHECK(succeeded && failures > 1);
    {
        test_allocator_state state = {0};
        litryn_source *one = NULL;
        CHECK(litryn_source_create(litryn_allocator_system(), "\"unterminated", 13, &one) ==
              LITRYN_OK);
        CHECK(litryn_token_stream_create(test_allocator_make(&state), &stream) == LITRYN_OK);
        state.fail = true;
        /* A single unfinished string emits its first token only at EOF. */
        CHECK(litryn_token_stream_lex(stream, one, 1) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(litryn_token_stream_source_revision(stream) == 0 &&
              litryn_token_stream_count(stream) == 0);
        CHECK(litryn_token_stream_source_length(stream) == 0 && state.live_count == 1);
        state.fail = false;
        CHECK(litryn_token_stream_lex(stream, old_source, 1) == LITRYN_OK);
        state.fail = true;
        CHECK(litryn_token_stream_lex(stream, one, 1) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(coverage(old_source, stream, (const unsigned char *)"old text", 8));
        state.fail = false;
        CHECK(litryn_token_stream_lex(stream, one, 1) == LITRYN_OK);
        CHECK(coverage(one, stream, (const unsigned char *)"\"unterminated", 13));
        litryn_source_destroy(one);
        CHECK(litryn_source_create(litryn_allocator_system(), NULL, 0, &one) == LITRYN_OK);
        state.fail = true;
        CHECK(litryn_token_stream_lex(stream, one, 1) ==
              LITRYN_OK); /* Empty lex needs no allocation. */
        CHECK(coverage(one, stream, NULL, 0));
        litryn_token_stream_destroy(stream);
        litryn_source_destroy(one);
        CHECK(state.live_count == 0 && !state.metadata_error);
    }
    litryn_source_destroy(new_source);
    litryn_source_destroy(old_source);
    return true;
}

static bool check_against_flat(const litryn_source *fragmented, litryn_token_stream *stream,
                               const unsigned char *bytes, size_t length)
{
    litryn_source *flat = NULL;
    litryn_token_stream *baseline = NULL;
    CHECK(litryn_source_create(litryn_allocator_system(), bytes, length, &flat) == LITRYN_OK);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &baseline) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(baseline, flat, 1) == LITRYN_OK);
    CHECK(coverage(flat, baseline, bytes, length));
    CHECK(litryn_token_stream_lex(stream, fragmented, litryn_source_revision(fragmented)) ==
          LITRYN_OK);
    CHECK(coverage(fragmented, stream, bytes, length));
    CHECK(equal_streams(baseline, stream));
    litryn_token_stream_destroy(baseline);
    litryn_source_destroy(flat);
    return true;
}

static bool arbitrary_bytes_and_edits(void)
{
    litryn_u32 random = UINT32_C(0x27d4eb2f);
    litryn_token_stream *stream = NULL;
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &stream) == LITRYN_OK);
    for (size_t trial = 0; trial < 128; ++trial)
    {
        unsigned char reference[1024];
        size_t length = (size_t)random_next(&random) % 257;
        litryn_source *source = NULL;
        for (size_t i = 0; i < length; ++i)
        {
            reference[i] = trial == 0 ? (unsigned char)i : (unsigned char)random_next(&random);
        }
        if (trial == 0)
        {
            length = 256;
            for (size_t i = 0; i < length; ++i)
            {
                reference[i] = (unsigned char)i; /* Exercise every possible byte. */
            }
        }
        CHECK(fragmented_source(reference, length, 1 + trial % 17, &random, &source));
        CHECK(check_against_flat(source, stream, reference, length));
        for (size_t step = 0; step < 32; ++step)
        {
            unsigned char insertion[16];
            const size_t start = (size_t)random_next(&random) % (length + 1);
            const size_t available = length - start;
            const size_t maximum_delete = available < 16 ? available : 16;
            const size_t deleted = (size_t)random_next(&random) % (maximum_delete + 1);
            const size_t inserted = (size_t)random_next(&random) % 17;
            const litryn_u64 revision = litryn_source_revision(source);
            for (size_t i = 0; i < inserted; ++i)
            {
                insertion[i] = (unsigned char)random_next(&random);
            }
            CHECK(inserted <= sizeof(reference) - (length - deleted));
            {
                const litryn_source_edit edit = {start, deleted, insertion, inserted};
                CHECK(litryn_source_apply(source, revision, &edit, 1) == LITRYN_OK);
            }
            CHECK(litryn_token_stream_source_revision(stream) == revision);
            memmove(reference + start + inserted, reference + start + deleted,
                    length - start - deleted);
            memcpy(reference + start, insertion, inserted);
            length = length - deleted + inserted;
            CHECK(check_against_flat(source, stream, reference, length));
        }
        litryn_source_destroy(source);
    }
    litryn_token_stream_destroy(stream);
    return true;
}

bool test_lexer(void)
{
    CHECK(lexical_forms());
    CHECK(fragmentation_invariance());
    CHECK(editing_and_arguments());
    CHECK(allocation_failures());
    CHECK(arbitrary_bytes_and_edits());
    return true;
}
