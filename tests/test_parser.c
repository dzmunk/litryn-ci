#include "parser_cursor.h"
#include "syntax_internal.h"
#include "test.h"
#include "test_syntax_check.h"
#include <string.h>
#include <time.h>

typedef struct corpus_case
{
    const char *id;
    const char *text;
    bool error;
    litryn_syntax_kind kind;
    size_t count;
} corpus_case;

static size_t count_kind(const litryn_syntax_tree *tree, litryn_syntax_kind kind)
{
    size_t count = 0;
    for (size_t i = 0; i < litryn_syntax_tree_node_count(tree); ++i)
    {
        litryn_syntax_node_info info;
        if (litryn_syntax_tree_node(tree, i, &info) == LITRYN_OK && info.kind == kind)
        {
            ++count;
        }
    }
    return count;
}

static bool parse_bytes(const void *bytes, size_t length, const corpus_case *expect)
{
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *tree = NULL;
    const litryn_allocator allocator = litryn_allocator_system();
    CHECK(litryn_source_create(allocator, bytes, length, &source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(allocator, &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &tree) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(tree, source, tokens, 1) == LITRYN_OK);
    CHECK(test_syntax_check(tree, source, tokens, bytes, length));
    if (expect != NULL)
    {
        if ((litryn_syntax_tree_diagnostic_count(tree) != 0) != expect->error ||
            count_kind(tree, expect->kind) != expect->count)
        {
            fprintf(stderr, "Corpus %s: diagnostics=%zu, %s=%zu (expected %zu)\n", expect->id,
                    litryn_syntax_tree_diagnostic_count(tree),
                    litryn_syntax_kind_name(expect->kind), count_kind(tree, expect->kind),
                    expect->count);
            CHECK(false);
        }
    }
    litryn_syntax_tree_destroy(tree);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return true;
}

#define CASE(id, text, error, kind, count) {id, text, error, LITRYN_SYNTAX_##kind, count}

static bool corpus(void)
{
    const corpus_case cases[] = {
        CASE("literal punctuation",
             "= Title\n- item\n1. item\n> quote\n`code` $ x $ **stars** ~~tilde~~", false,
             PARAGRAPH, 1),
        CASE("punctuation owns no raw region", "`\\strong{body}` $ \\emph{body} $", false, STRONG,
             1),
        CASE("punctuation does not shield comments", "`before\n-- comment\nafter`", false, COMMENT,
             1),
        CASE("punctuation does not shield braces", "` } `", true, ERROR, 1),
        CASE("generic heading name", "\\heading(level: 2){Body}", false, CONSTRUCT, 1),
        /* A dot before a letter qualifies an atom's name, which empty options end before it; a
         * sentence's dot, or one before a digit, ends it by itself. */
        CASE("dot and letter qualify a name", "\\story{a\\newline.x}", false, NEWLINE, 0),
        CASE("options end a name before a dot", "\\story{a\\newline().x}", false, NEWLINE, 1),
        CASE("sentence dot ends a name", "\\story{a\\newline. x}", false, NEWLINE, 1),
        CASE("dot and digit end a name", "\\story{a\\newline.5}", false, NEWLINE, 1),
        CASE("qualified invocation", "\\vendor.pair(size: 12pt, label: \"x\"){Left}{Right}", false,
             CONTENT, 2),
        CASE("record and sequence", "\\call(value: (size: 12pt), items: [1, 2])", false, RECORD, 1),
        CASE("quantity arithmetic", "\\call(size: 10pt + 2pt)", false, BINARY, 1),
        CASE("source constructor rejected", "\\call(value: asset(\"x\"))", true, SYMBOL, 1),
        CASE("missing binding value", "\\call(size: , label: \"x\")", true, MISSING, 1),
        CASE("explicit space", "a\\space()b", false, SPACE, 1),
        CASE("nonempty space options", "a\\space(2)b", true, SPACE, 1),
        CASE("space kind", "a\\space(thin)b\\space( digit )c", false, SPACE, 2),
        CASE("unknown space kind", "a\\space(wide)b", true, SPACE, 1),
        CASE("two space kinds", "a\\space(thin, em)b", true, SPACE, 1),
        CASE("space cannot own Content", "a\\space{body}b", true, SPACE, 1),
        /* A text atom alone on its line is of the paragraph round it. */
        CASE("space alone on its line", "a\n\\space\nb", false, PARAGRAPH, 1),
        CASE("tab alone on its line", "a\n\\tab\nb", false, PARAGRAPH, 1),
        CASE("page number alone on its line", "a\n\\page-number\nb", false, PARAGRAPH, 1),
        CASE("bare formatting", "\\strong", true, STRONG, 1),
        CASE("formatting rejects options", "\\emph(x: 1){body}", true, EMPHASIS, 1),
        CASE("empty formatting", "\\emph(){}", false, EMPHASIS, 1),
        CASE("strike formatting", "\\strike{body}", false, STRIKE, 1),
        CASE("literal stars", "**strong** *emphasis* ~~strike~~", false, STRONG, 0),
        CASE("owned presentation flow", "\\strong{before\n\\format{inside}\nafter}", false, STRONG,
             1),
        CASE("Lua is opaque", "\\lua{return '}`$--'}", false, LUA, 1),
        CASE("quoted values shield comments", "\\call(label: \"-- x\")", false, COMMENT, 0),
        CASE("qualified built-in name is generic", "\\vendor.strong{x}", false, CONSTRUCT, 1),
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        if (!parse_bytes(cases[i].text, strlen(cases[i].text), &cases[i]))
        {
            fprintf(stderr, "Failed parser corpus %s\n", cases[i].id);
            return false;
        }
    }
    return true;
}

static litryn_u32 random_next(litryn_u32 *state)
{
    *state = *state * UINT32_C(1664525) + UINT32_C(1013904223);
    return *state;
}

static bool fragmented_source(const unsigned char *bytes, size_t length, size_t chunk,
                              litryn_source **out)
{
    litryn_source *source = NULL;
    size_t remaining = length;
    CHECK(litryn_source_create(litryn_allocator_system(), NULL, 0, &source) == LITRYN_OK);
    while (remaining != 0)
    {
        const size_t take = remaining < chunk ? remaining : chunk;
        const litryn_source_edit edit = {0, 0, bytes + remaining - take, take};
        CHECK(litryn_source_apply(source, litryn_source_revision(source), &edit, 1) == LITRYN_OK);
        remaining -= take;
    }
    *out = source;
    return true;
}

static bool parse_existing(litryn_syntax_tree *tree, litryn_token_stream *tokens,
                           const litryn_source *source, const void *bytes, size_t length)
{
    const litryn_u64 revision = litryn_source_revision(source);
    CHECK(litryn_token_stream_lex(tokens, source, revision) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(tree, source, tokens, revision) == LITRYN_OK);
    CHECK(test_syntax_check(tree, source, tokens, bytes, length));
    return true;
}

static bool fragmentation(void)
{
    const unsigned char bytes[] =
        "\xef\xbb\xbf\\ns(x: module.Type){Body}\r\n"
        "\\qualified.name(\r\n a: \"escaped \\\" \\u{12} \\n\",\r\n b := 1,\r\n"
        " layout: (width: -1200.0cm, height: 2cm / 2,),\n -- ==[ open ]=] near ]== \n"
        " z: \\lua{local a = [==[}]=]]==] -- comment\r\n return {a,2}},\n"
        " broken: \"unterminated\n next: 2,\n){quotes \" // \\call(body) \xc3\xa9\0\xff}";
    const size_t length = sizeof(bytes) - 1;
    litryn_source *original = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *baseline = NULL;
    litryn_syntax_tree *tree = NULL;
    CHECK(litryn_source_create(litryn_allocator_system(), bytes, length, &original) == LITRYN_OK);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &baseline) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &tree) == LITRYN_OK);
    CHECK(parse_existing(baseline, tokens, original, bytes, length));
    for (size_t split = 0; split <= length; ++split)
    {
        litryn_source *source = NULL;
        const litryn_source_edit edit = {split, 0, bytes + split, length - split};
        CHECK(litryn_source_create(litryn_allocator_system(), bytes, split, &source) == LITRYN_OK);
        CHECK(litryn_source_apply(source, 1, &edit, 1) == LITRYN_OK);
        CHECK(parse_existing(tree, tokens, source, bytes, length));
        CHECK(test_syntax_equal(tree, baseline));
        litryn_source_destroy(source);
    }
    for (size_t chunk = 1; chunk <= 17; ++chunk)
    {
        litryn_source *source = NULL;
        CHECK(fragmented_source(bytes, length, chunk, &source));
        CHECK(parse_existing(tree, tokens, source, bytes, length));
        CHECK(test_syntax_equal(tree, baseline));
        litryn_source_destroy(source);
    }
    /* A contextual String ends at NL inside a single EOF-sized lexer candidate;
     * the following binding and closing Content own later slices of that token. */
    {
        bool split_string = false;
        bool joined_payload = false;
        size_t previous_token = LITRYN_SYNTAX_NONE;
        for (size_t i = 0; i < litryn_syntax_tree_node_count(tree); ++i)
        {
            const litryn_syntax_node_info n = test_syntax_record(tree, i).info;
            if (n.kind == LITRYN_SYNTAX_LUA_PAYLOAD && n.slice_count > 1)
            {
                joined_payload = true;
            }
            for (size_t j = 0; j < n.slice_count; ++j)
            {
                litryn_syntax_slice slice;
                litryn_token token;
                CHECK(litryn_syntax_tree_slice(tree, i, j, &slice) == LITRYN_OK);
                CHECK(litryn_syntax_tree_ledger_token(tree, slice.token_index, &token) ==
                      LITRYN_OK);
                if (previous_token == slice.token_index &&
                    (token.kind == LITRYN_TOKEN_UNTERMINATED_STRING ||
                     token.kind == LITRYN_TOKEN_STRING_CANDIDATE))
                {
                    split_string = true;
                }
                previous_token = slice.token_index;
            }
        }
        CHECK(split_string && joined_payload);
    }
    litryn_syntax_tree_destroy(tree);
    litryn_syntax_tree_destroy(baseline);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(original);
    {
        const unsigned char inline_bytes[] =
            "\\@ \\[ \\] \\\\ \\$ \\` \\q\n"
            "`@ref(x) [y] ] // /* $ z $`\n"
            "``one ` two``\n"
            "$  @ref(x) [y] \\] \\\\$ \\\\\\$   $\r\n"
            "$ unfinished\r\n"
            "\\strong{outer \\emph{inner} outer}\n"
            "\\emph{See \\ref(x) `[opaque]` $ \\strong{opaque} $ {\\emph{nested}} now}\r\n"
            "This is \\emph{one\r\nemphasized span} here.\n";
        const size_t inline_length = sizeof(inline_bytes) - 1;
        CHECK(litryn_source_create(litryn_allocator_system(), inline_bytes, inline_length,
                                   &original) == LITRYN_OK);
        CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &baseline) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &tree) == LITRYN_OK);
        CHECK(parse_existing(baseline, tokens, original, inline_bytes, inline_length));
        for (size_t split = 0; split <= inline_length; ++split)
        {
            litryn_source *source = NULL;
            const litryn_source_edit edit = {split, 0, inline_bytes + split, inline_length - split};
            CHECK(litryn_source_create(litryn_allocator_system(), inline_bytes, split, &source) ==
                  LITRYN_OK);
            CHECK(litryn_source_apply(source, 1, &edit, 1) == LITRYN_OK);
            CHECK(parse_existing(tree, tokens, source, inline_bytes, inline_length));
            CHECK(test_syntax_equal(tree, baseline));
            litryn_source_destroy(source);
        }
        litryn_syntax_tree_destroy(tree);
        litryn_syntax_tree_destroy(baseline);
        litryn_token_stream_destroy(tokens);
        litryn_source_destroy(original);
    }
    return true;
}

/* A cursor and a lookahead copy each hold exactly the unread part of their
 * own span, including after a jump across pieces or a seek back from the end. */
static bool current_span(const litryn_parser_cursor *cursor)
{
    const unsigned char *bytes = NULL;
    size_t available = 0;
    const bool present = litryn_source_cursor_span(&cursor->source, &bytes, &available);
    CHECK(cursor->position == cursor->source.position);
    CHECK(cursor->bytes == bytes && cursor->available == available);
    CHECK(present == (cursor->position < litryn_source_length(cursor->source.source)));
    return true;
}

/* A peek reads the byte that far ahead whether it lies in the cursor's span or any later one, and
 * past the end reads none: from every position of sources split into spans of every small size,
 * each of which parses as the source made whole does. */
static bool peeks_across_spans(void)
{
    const unsigned char bytes[] = "\\paginate(s){a\\strong{b}\r\n-- c\n\\x(y: 1){\xc3\xa9\0}}";
    const size_t length = sizeof(bytes) - 1;
    litryn_source *whole = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *cold = NULL;
    litryn_syntax_tree *tree = NULL;
    CHECK(litryn_source_create(litryn_allocator_system(), bytes, length, &whole) == LITRYN_OK);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &cold) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &tree) == LITRYN_OK);
    CHECK(parse_existing(cold, tokens, whole, bytes, length));
    for (size_t chunk = 1; chunk <= 7; ++chunk)
    {
        litryn_source *source = NULL;
        CHECK(fragmented_source(bytes, length, chunk, &source));
        litryn_parser_cursor cursor;
        CHECK(litryn_parser_cursor_init(source, litryn_source_revision(source), &cursor) ==
              LITRYN_OK);
        for (size_t i = 0; i <= length; ++i)
        {
            CHECK(current_span(&cursor));
            litryn_parser_cursor ahead_copy = cursor;
            litryn_parser_advance(&ahead_copy, length - i);
            CHECK(current_span(&ahead_copy) && litryn_parser_peek(&ahead_copy, 0) < 0);
            CHECK(litryn_parser_cursor_seek(&ahead_copy, i) == LITRYN_OK);
            CHECK(current_span(&ahead_copy) && ahead_copy.bytes == cursor.bytes &&
                  ahead_copy.available == cursor.available);
            for (size_t ahead = 0; ahead <= length - i + 1; ++ahead)
            {
                CHECK(litryn_parser_peek(&cursor, ahead) ==
                      (i + ahead < length ? bytes[i + ahead] : -1));
            }
            CHECK(litryn_parser_peek(&cursor, SIZE_MAX) == -1);
            if (i < length)
            {
                litryn_parser_advance(&cursor, 1);
            }
        }
        CHECK(parse_existing(tree, tokens, source, bytes, length));
        CHECK(test_syntax_equal(tree, cold));
        litryn_source_destroy(source);
    }
    litryn_syntax_tree_destroy(tree);
    litryn_syntax_tree_destroy(cold);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(whole);
    puts("PASS peeks across spans: every lookahead from every position of split sources, each "
         "parsed as the whole source");
    return true;
}

/* What ends or parts a text does so at every place of it: a source in spans of a byte, which are
 * read one by one, parses as the source made whole, whose text is read eight bytes at a time. */
static bool text_ends_at_every_place(void)
{
    static const char *const ends[] = {
        "\\strong{b}", "\\*",  "{",      "}",    "^{b}",     "_{b}",    "^", "_",
        "|",           "-",    "-- c\n", "\n",   "\r\n",     "[",       "]", "~",
        "\t",          "\x7f", "\x01",   "\xff", "\xc3\xa9", "\xdb\x9b"};
    static const char letters[] = "abcd fghijklmno qrstuvwxy";
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *whole = NULL;
    litryn_syntax_tree *apart = NULL;
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &whole) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &apart) == LITRYN_OK);
    for (size_t i = 0; i < sizeof(ends) / sizeof(*ends); ++i)
    {
        for (int at = 0; at <= 18; ++at)
        {
            char text[80];
            const int made = snprintf(text, sizeof(text), "\\paginate(s){%.*s%s%s}", at, letters,
                                      ends[i], letters + at);
            CHECK(made > 0 && (size_t)made < sizeof(text));
            const unsigned char *bytes = (const unsigned char *)text;
            litryn_source *one = NULL;
            litryn_source *spans = NULL;
            CHECK(litryn_source_create(litryn_allocator_system(), text, (size_t)made, &one) ==
                  LITRYN_OK);
            CHECK(fragmented_source(bytes, (size_t)made, 1, &spans));
            CHECK(parse_existing(whole, tokens, one, bytes, (size_t)made));
            CHECK(parse_existing(apart, tokens, spans, bytes, (size_t)made));
            CHECK(test_syntax_equal(whole, apart));
            litryn_source_destroy(spans);
            litryn_source_destroy(one);
        }
    }
    litryn_syntax_tree_destroy(apart);
    litryn_syntax_tree_destroy(whole);
    litryn_token_stream_destroy(tokens);
    puts("PASS text ends at every place: 22 ends at 19 places of a text, each parsed in one span "
         "as in spans of a byte");
    return true;
}

static bool cursor_and_slices(void)
{
    const unsigned char bytes[] =
        "\\x(\r\n width :== 1,\r\n text: \"unterminated\r\n next: 1\r\n){// \\call(body)}";
    const size_t length = sizeof(bytes) - 1;
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *tree = NULL;
    litryn_parser_cursor cursor;
    bool string_slice = false;
    bool run_slice = false;
    CHECK(fragmented_source(bytes, length, 1, &source));
    CHECK(litryn_parser_cursor_init(source, litryn_source_revision(source), &cursor) == LITRYN_OK);
    for (size_t i = 0; i < length; ++i)
    {
        const litryn_parser_cursor saved = cursor;
        CHECK(cursor.position == i && litryn_parser_peek(&cursor, 0) == bytes[i]);
        CHECK(litryn_parser_peek(&cursor, SIZE_MAX) == -1);
        if (i + 1 < length)
        {
            CHECK(litryn_parser_peek(&cursor, 1) == bytes[i + 1]);
        }
        if (bytes[i] == '\r')
        {
            CHECK(litryn_parser_newline(&cursor) == 2);
        }
        litryn_parser_advance(&cursor, 1);
        CHECK(litryn_parser_peek(&saved, 0) == bytes[i]);
    }
    CHECK(litryn_parser_peek(&cursor, 0) == -1 && litryn_parser_newline(&cursor) == 0);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &tree) == LITRYN_OK);
    CHECK(parse_existing(tree, tokens, source, bytes, length));
    CHECK(count_kind(tree, LITRYN_SYNTAX_BINDING) == 3);
    CHECK(count_kind(tree, LITRYN_SYNTAX_CONSTRUCT) == 2);
    CHECK(count_kind(tree, LITRYN_SYNTAX_COMMENT) == 0);
    for (size_t i = 0; i < litryn_syntax_tree_node_count(tree); ++i)
    {
        const litryn_syntax_node_record n = test_syntax_record(tree, i);
        for (size_t j = 0; j < n.info.slice_count; ++j)
        {
            litryn_syntax_slice slice;
            litryn_token token;
            CHECK(litryn_syntax_tree_slice(tree, i, j, &slice) == LITRYN_OK);
            CHECK(litryn_syntax_tree_ledger_token(tree, slice.token_index, &token) == LITRYN_OK);
            if (token.kind == LITRYN_TOKEN_UNTERMINATED_STRING && slice.length < token.length)
            {
                string_slice = true;
            }
            if (token.kind == LITRYN_TOKEN_TEXT && slice.length < token.length)
            {
                run_slice = true;
            }
        }
    }
    /* The unclosed String lexer candidate also encloses the later slashes; test
     * the independently emitted comment candidate with a separate parse below. */
    CHECK(string_slice && run_slice);
    litryn_syntax_tree_destroy(tree);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    {
        const corpus_case cases[] = {
            CASE("raw comment data", "text // \\call(body)", false, COMMENT, 0),
            CASE("raw comment slicing", "text // \\call(body)", false, CONSTRUCT, 1),
            CASE("String comment data", "\\x(x: \"// /* */\")", false, COMMENT, 0),
            CASE("raw quotes", "quotes \" \\x(a: 1)", false, CONSTRUCT, 1),
            CASE("opaque call across lines", "\\x(x: \\lua{local a = token\n(x); return a})", false,
                 LUA, 1),
            CASE("opaque invalid Lua", "\\x(x: \\lua{local a = if\n(x) {1} else {2}})", false, LUA,
                 1),
            CASE("token sibling", "\\x(\n width: token(\n height: 2,\n)", true, BINDING, 2),
            CASE("valid structural blank", "\\x(x: 1 +\n\n 2)", false, BINARY, 1),
            CASE("missing before comma", "\\x(a:, b:, c: 1)", true, BINDING, 3),
            CASE("ancestor code", "{\\x(x: \\lua{local a = 1\n a}", true, CONTENT, 1),
            CASE("unrelated closer", "\\x(x: 1, } y: 2)", true, BINDING, 2),
            CASE("scope blank recovery", "\\x(x: =\n\n\\next{kept}", true, CONSTRUCT, 2),
            CASE("qualified keywords", "\\x(true.value, false.none, auto.x, none.y)", false, SYMBOL,
                 4),
            CASE("numeric edges", "\\x(a: 1e, b: 01, c: 1.0, d: 0.001cm, e: 3 - 2)", false,
                 QUANTITY, 2),
            /* A binary + or - needs spaces around it (LANGUAGE §12): OPERATOR_SPACING. */
            CASE("binary spacing", "\\x(e: 3-2, f: 3 +2, g: a- 2, h: 3 - -2, i: -2)", true, BINARY,
                 4),
            /* A colour is `#` and six hexadecimal digits (LANGUAGE §5): COLOR_DIGITS. */
            CASE("colour digits", "\\x(a: #0a0ac8, b: [#0A0AC8, #ffffff], c: \\y(#000000))", false,
                 COLOR, 4),
            CASE("other digits", "\\x(a: #0a0ac, b: #0a0ac8ff, c: #0a0acg, d: #, e: 1)", true,
                 COLOR, 0),
            CASE("digits in text", "#0a0ac8 {#0a0}", false, COLOR, 0),
            CASE("empty block", "\\lua{}", false, LUA, 1),
            CASE("opaque Lua local", "\\lua{local a = 1}", false, LUA, 1),
            CASE("trailing result semicolon", "\\lua{function f() return 1; end}", false, LUA, 1),
            CASE("inline generic name", "text \\call word{body}", false, CONSTRUCT, 1),
            CASE("escaped shell", "\\@x \\[ \\] \\ plain@example.com", true, CONSTRUCT, 0)};
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        {
            CHECK(parse_bytes(cases[i].text, strlen(cases[i].text), &cases[i]));
        }
    }
    return true;
}

/* The sequential walk (lowering's) reads every node as the per-node accessors do, from the first
 * node, from one in the middle and from the end. */
static bool walk_matches(const litryn_syntax_tree *tree)
{
    const size_t count = litryn_syntax_tree_node_count(tree);
    const size_t starts[] = {0, count / 2, count};
    for (size_t k = 0; k < sizeof(starts) / sizeof(starts[0]); ++k)
    {
        litryn_syntax_walk walk;
        CHECK(litryn_syntax_walk_begin(tree, starts[k], &walk) == LITRYN_OK);
        litryn_syntax_node_info read, info;
        size_t child = 0, sibling = 0, expected_child = 0, expected_sibling = 0;
        for (size_t id = starts[k]; id < count; ++id)
        {
            CHECK(litryn_syntax_walk_next(&walk, &read, &child, &sibling));
            CHECK(litryn_syntax_tree_node(tree, id, &info) == LITRYN_OK &&
                  litryn_syntax_tree_first_child(tree, id, &expected_child) == LITRYN_OK &&
                  litryn_syntax_tree_next_sibling(tree, id, &expected_sibling) == LITRYN_OK);
            CHECK(read.kind == info.kind && read.flags == info.flags && read.start == info.start &&
                  read.length == info.length && read.child_count == info.child_count &&
                  read.slice_count == info.slice_count && read.expected == info.expected &&
                  read.expected_byte == info.expected_byte && child == expected_child &&
                  sibling == expected_sibling);
            /* Edit scopes ask for the next sibling with the record. They
             * never inspect token slices. Compare both forms with the walk. */
            for (size_t slices = 0; slices < 2; ++slices)
            {
                litryn_syntax_node_info entry;
                size_t next = 0;
                CHECK(litryn_syntax_read_node(tree, id, &entry, &next, slices != 0) == LITRYN_OK);
                CHECK(read.kind == entry.kind && read.flags == entry.flags &&
                      read.start == entry.start && read.length == entry.length &&
                      read.child_count == entry.child_count &&
                      entry.slice_count == (slices ? read.slice_count : 0) &&
                      read.expected == entry.expected &&
                      read.expected_byte == entry.expected_byte && next == sibling);
            }
        }
        CHECK(!litryn_syntax_walk_next(&walk, &read, &child, &sibling));
    }
    litryn_syntax_walk past;
    CHECK(litryn_syntax_walk_begin(tree, count + 1, &past) == LITRYN_ERROR_INVALID_ARGUMENT);
    return true;
}

static bool random_inputs(void)
{
    litryn_u32 seed = UINT32_C(0x73189a41);
    const unsigned char syntax[] = "\\x(a: 1/2, q: (z: 1,))@[]{}\"\\\r\n/* */lua local ";
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *tree = NULL;
    litryn_syntax_tree *flat_tree = NULL;
    litryn_syntax_tree *fresh_tree = NULL; /* Every look ahead parsed afresh: the memo's oracle. */
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &tree) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &flat_tree) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &fresh_tree) == LITRYN_OK);
    fresh_tree->test_disable_lookahead_memo = true;
    for (size_t trial = 0; trial < 128; ++trial)
    {
        unsigned char bytes[512];
        size_t length = random_next(&seed) % 257u;
        litryn_source *source = NULL;
        for (size_t i = 0; i < length; ++i)
        {
            const litryn_u32 value = random_next(&seed);
            bytes[i] = trial % 2 == 0 ? (unsigned char)(value >> 24)
                                      : syntax[value % (sizeof(syntax) - 1)];
        }
        CHECK(fragmented_source(bytes, length, 1u + random_next(&seed) % 13u, &source));
        for (size_t operation = 0; operation < 33; ++operation)
        {
            litryn_source *flat = NULL;
            CHECK(parse_existing(tree, tokens, source, bytes, length));
            CHECK(litryn_source_create(litryn_allocator_system(), bytes, length, &flat) ==
                  LITRYN_OK);
            CHECK(parse_existing(flat_tree, tokens, flat, bytes, length));
            CHECK(test_syntax_equal(tree, flat_tree));
            CHECK(parse_existing(fresh_tree, tokens, flat, bytes, length));
            CHECK(test_syntax_equal(tree, fresh_tree));
            CHECK(walk_matches(tree));
            litryn_source_destroy(flat);
            if (operation < 32)
            {
                unsigned char inserted[8];
                const size_t start = random_next(&seed) % (length + 1);
                const size_t deleted = random_next(&seed) % (length - start + 1);
                const size_t count = random_next(&seed) % sizeof(inserted);
                litryn_source_edit edit;
                for (size_t i = 0; i < count; ++i)
                {
                    const litryn_u32 value = random_next(&seed);
                    inserted[i] = trial % 2 == 0 ? (unsigned char)(value >> 24)
                                                 : syntax[value % (sizeof(syntax) - 1)];
                }
                edit = (litryn_source_edit){start, deleted, inserted, count};
                CHECK(litryn_source_apply(source, litryn_source_revision(source), &edit, 1) ==
                      LITRYN_OK);
                memmove(bytes + start + count, bytes + start + deleted, length - start - deleted);
                memcpy(bytes + start, inserted, count);
                length = length - deleted + count;
                CHECK(length <= sizeof(bytes));
            }
        }
        litryn_source_destroy(source);
    }
    litryn_syntax_tree_destroy(flat_tree);
    litryn_syntax_tree_destroy(fresh_tree);
    litryn_syntax_tree_destroy(tree);
    litryn_token_stream_destroy(tokens);
    return true;
}

static bool lifecycle_and_failure(void)
{
    const unsigned char a[] = "\\a(width: 1, text: {original})";
    const unsigned char b[] = "\\b(x: Length, body: Content){\n"
                              "ordinary punctuation ] @word $ "
                              "\\strong{outer \\emph{inner} outer} \\emph{unfinished\n"
                              "\\x(width: (10cm + 2mm) / 2, value: \\lua{"
                              "local t = {text = [=[} \\call(body)]=]}\nreturn t})"
                              "{\\call(body)}\n}";
    litryn_source *source_a = NULL;
    litryn_source *source_b = NULL;
    litryn_token_stream *tokens_a = NULL;
    litryn_token_stream *tokens_b = NULL;
    litryn_syntax_tree *tree = NULL;
    litryn_syntax_tree *baseline = NULL;
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    litryn_syntax_node_info unchanged = {0};
    size_t failure_count = 0;
    state.fail = true;
    CHECK(litryn_syntax_tree_create(allocator, &tree) == LITRYN_ERROR_OUT_OF_MEMORY &&
          tree == NULL);
    state.fail = false;
    CHECK(litryn_syntax_tree_create(allocator, &tree) == LITRYN_OK);
    CHECK(litryn_syntax_tree_source_revision(tree) == 0 &&
          litryn_syntax_tree_source_length(tree) == 0);
    CHECK(litryn_syntax_tree_root(tree) == LITRYN_SYNTAX_NONE &&
          litryn_syntax_tree_node_count(tree) == 0);
    CHECK(litryn_syntax_tree_node(tree, 0, &unchanged) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(unchanged.kind == LITRYN_SYNTAX_SOURCE);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &baseline) == LITRYN_OK);
    CHECK(litryn_source_create(litryn_allocator_system(), a, sizeof(a) - 1, &source_a) ==
          LITRYN_OK);
    CHECK(fragmented_source(b, sizeof(b) - 1, 1, &source_b));
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens_a) == LITRYN_OK);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens_b) == LITRYN_OK);
    CHECK(parse_existing(tree, tokens_a, source_a, a, sizeof(a) - 1));
    CHECK(parse_existing(baseline, tokens_a, source_a, a, sizeof(a) - 1));
    CHECK(litryn_token_stream_lex(tokens_b, source_b, litryn_source_revision(source_b)) ==
          LITRYN_OK);
    for (size_t nth = 1; nth < 512; ++nth)
    {
        litryn_syntax_tree before;
        const size_t live = state.live_count;
        litryn_result result;
        memcpy(&before, tree, sizeof(before));
        state.fail_on_attempt = state.attempts + nth;
        result =
            litryn_syntax_tree_parse(tree, source_b, tokens_b, litryn_source_revision(source_b));
        state.fail_on_attempt = 0;
        if (result == LITRYN_OK)
        {
            CHECK(test_syntax_check(tree, source_b, tokens_b, b, sizeof(b) - 1));
            CHECK(litryn_syntax_tree_source_revision(tree) == litryn_source_revision(source_b));
            break;
        }
        ++failure_count;
        CHECK(result == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(memcmp(&before, tree, sizeof(before)) == 0);
        CHECK(test_syntax_equal(tree, baseline));
        CHECK(state.live_count == live && !state.metadata_error);
        CHECK(test_syntax_check(tree, source_a, tokens_a, a, sizeof(a) - 1));
        /* Input source and lexer descriptors also survived every attempted stage. */
        CHECK(parse_existing(baseline, tokens_a, source_a, a, sizeof(a) - 1));
        {
            unsigned char copied[sizeof(b) - 1];
            CHECK(litryn_source_copy(source_b, litryn_source_revision(source_b), 0, sizeof(copied),
                                     copied) == LITRYN_OK);
            CHECK(memcmp(copied, b, sizeof(copied)) == 0);
        }
    }
    CHECK(failure_count != 0 && failure_count < 511);
    CHECK(litryn_syntax_tree_parse(tree, source_a, tokens_a, 0) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(litryn_syntax_tree_parse(NULL, source_a, tokens_a, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_syntax_tree_parse(tree, NULL, tokens_a, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_syntax_tree_parse(tree, source_a, NULL, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    {
        litryn_source *different = NULL;
        CHECK(litryn_source_create(litryn_allocator_system(), "x", 1, &different) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(tree, different, tokens_a, 1) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        litryn_source_destroy(different);
    }
    CHECK(parse_existing(tree, tokens_a, source_a, a, sizeof(a) - 1));
    {
        const litryn_source_edit edit = {1, 1, "changed", 7};
        CHECK(litryn_source_apply(source_a, 1, &edit, 1) == LITRYN_OK);
        CHECK(litryn_syntax_tree_source_revision(tree) == 1 &&
              litryn_token_stream_source_revision(tokens_a) == 1);
        CHECK(litryn_syntax_tree_parse(tree, source_a, tokens_a, 2) ==
              LITRYN_ERROR_REVISION_MISMATCH);
        CHECK(test_syntax_equal(tree, baseline));
        CHECK(litryn_token_stream_lex(tokens_a, source_a, 2) == LITRYN_OK);
        CHECK(test_syntax_equal(tree, baseline)); /* Ledger outlives stream replacement. */
        CHECK(litryn_syntax_tree_parse(tree, source_a, tokens_a, 2) == LITRYN_OK);
        CHECK(litryn_syntax_tree_source_revision(tree) == 2);
    }
    litryn_token_stream_destroy(tokens_a);
    litryn_token_stream_destroy(tokens_b);
    litryn_source_destroy(source_a);
    litryn_source_destroy(source_b);
    CHECK(litryn_syntax_tree_node_count(tree) > 0);
    CHECK(litryn_syntax_tree_node(tree, litryn_syntax_tree_root(tree), &unchanged) == LITRYN_OK);
    CHECK(litryn_syntax_tree_node(tree, SIZE_MAX, &unchanged) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_syntax_tree_node(tree, 0, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_syntax_tree_source_revision(NULL) == 0 &&
          litryn_syntax_tree_root(NULL) == LITRYN_SYNTAX_NONE);
    {
        litryn_token token = {0};
        litryn_syntax_slice slice = {0};
        litryn_syntax_diagnostic diagnostic = {0};
        size_t id = 123;
        litryn_syntax_tree *same = tree;
        state.fail = true;
        CHECK(litryn_syntax_tree_create(allocator, &same) == LITRYN_ERROR_OUT_OF_MEMORY &&
              same == tree);
        state.fail = false;
        CHECK(litryn_syntax_tree_create(allocator, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_syntax_tree_first_child(NULL, 0, &id) == LITRYN_ERROR_INVALID_ARGUMENT &&
              id == 123);
        CHECK(litryn_syntax_tree_first_child(tree, SIZE_MAX, &id) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              id == 123);
        CHECK(litryn_syntax_tree_next_sibling(tree, SIZE_MAX, &id) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              id == 123);
        CHECK(litryn_syntax_tree_first_child(tree, 0, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_syntax_tree_next_sibling(tree, 0, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_syntax_tree_slice(tree, 0, 0, &slice) == LITRYN_ERROR_INVALID_ARGUMENT &&
              slice.length == 0);
        CHECK(litryn_syntax_tree_slice(tree, SIZE_MAX, 0, &slice) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_syntax_tree_slice(NULL, 0, 0, &slice) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_syntax_tree_ledger_token(tree, SIZE_MAX, &token) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              token.length == 0);
        CHECK(litryn_syntax_tree_ledger_token(tree, 0, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_syntax_tree_diagnostic(tree, SIZE_MAX, &diagnostic) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              diagnostic.length == 0);
        CHECK(litryn_syntax_tree_diagnostic(tree, 0, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(strcmp(litryn_syntax_kind_name(LITRYN_SYNTAX_BINDING), "BINDING") == 0);
        CHECK(strcmp(litryn_syntax_kind_name(LITRYN_SYNTAX_EMPHASIS), "EMPHASIS") == 0);
        CHECK(strcmp(litryn_syntax_kind_name(LITRYN_SYNTAX_STRONG), "STRONG") == 0);
        CHECK(strcmp(litryn_syntax_kind_name(LITRYN_SYNTAX_STRIKE), "STRIKE") == 0);
        CHECK(strcmp(litryn_syntax_diagnostic_name(LITRYN_SYNTAX_DIAG_NESTING), "NESTING") == 0);
        CHECK(litryn_syntax_kind_name((litryn_syntax_kind)-1) != NULL);
        CHECK(litryn_syntax_diagnostic_name((litryn_syntax_diagnostic_code)-1) != NULL);
    }
    litryn_syntax_tree_destroy(tree);
    litryn_syntax_tree_destroy(baseline);
    litryn_syntax_tree_destroy(NULL);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
          !state.metadata_error);
    return true;
}

static bool depth_and_prefixes(void)
{
    unsigned char deep[20032];
    const char *prefixes[] = {
        "\\x(x:   (((1))))", "\\call(label: \"x\"){\n\\call(body)}",
        "\\lua{function f(x) local y = x + 1; if y > 0 then return y else return -y end end}",
        "\\x(x: \"\\u{1234} \\\"\", y: (), z: token(ns.body))"};
    for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); ++i)
    {
        for (size_t length = 0; length <= strlen(prefixes[i]); ++length)
        {
            CHECK(parse_bytes(prefixes[i], length, NULL));
        }
    }
    for (size_t mode = 0; mode < 4; ++mode)
    {
        size_t length = 0;
        if (mode == 0 || mode == 3)
        {
            memcpy(deep, "\\x(x:   ", 8);
            length = 8;
        }
        for (size_t i = 0; i < 5000; ++i)
        {
            if (mode == 2)
            {
                memcpy(deep + length, "\\a(", 3);
                length += 3;
            }
            else
            {
                deep[length++] = mode == 0 ? '(' : mode == 1 ? '{' : '+';
            }
        }
        deep[length++] = '1';
        for (size_t i = 0; i < 5000 && mode != 3; ++i)
        {
            deep[length++] = mode == 1 ? '}' : ')';
        }
        if (mode == 0 || mode == 3)
        {
            deep[length++] = ')';
        }
        litryn_source *source = NULL;
        litryn_token_stream *tokens = NULL;
        litryn_syntax_tree *tree = NULL;
        bool limit = false;
        CHECK(litryn_source_create(litryn_allocator_system(), deep, length, &source) == LITRYN_OK);
        CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &tree) == LITRYN_OK);
        CHECK(parse_existing(tree, tokens, source, deep, length));
        for (size_t i = 0; i < litryn_syntax_tree_diagnostic_count(tree); ++i)
        {
            litryn_syntax_diagnostic diagnostic;
            CHECK(litryn_syntax_tree_diagnostic(tree, i, &diagnostic) == LITRYN_OK);
            CHECK(diagnostic.code != LITRYN_SYNTAX_DIAG_NESTING || !limit); /* Told once. */
            limit = limit || diagnostic.code == LITRYN_SYNTAX_DIAG_NESTING;
            /* The parentheses around what was not read are in order. */
            CHECK(mode != 0 || diagnostic.code != LITRYN_SYNTAX_DIAG_AGGREGATE);
        }
        CHECK(limit);
        litryn_syntax_tree_destroy(tree);
        litryn_token_stream_destroy(tokens);
        litryn_source_destroy(source);
    }
    /* Large left-associated trees exercise iterative CST validation/traversal. */
    memcpy(deep, "\\x(x:   ", 8);
    for (size_t i = 0; i < 4000; ++i)
    {
        memcpy(deep + 8 + i * 4, "1 + ", 4);
    }
    memcpy(deep + 16008, "1)", 2);
    CHECK(parse_bytes(deep, 16010, NULL));
    {
        const unsigned char bytes[] = {0xef, 0xbb, 0xbf, 0,    0xff, 0xc0, 0xaf,
                                       '\n', '\r', '\n', '\r', 0xe2, 0x82};
        CHECK(parse_bytes(bytes, sizeof(bytes), NULL));
    }
    return true;
}

/* A construct is parsed once wherever it stands (FRONTEND "Standalone constructs"): constructs
 * nested 28 deep, each alone on its line or after a paragraph's line, and those that all close on
 * one line, so that the outermost alone is standalone, parse at once, each one construct, where
 * parsing each level twice (a trial, then again) took 2^28 parses. */
static bool nested_standalone(void)
{
    enum
    {
        DEPTH = 28
    };

    for (int form = 0; form < 4; ++form)
    {
        const bool prose = form % 2 != 0;
        const bool closed = form / 2 != 0;
        char text[DEPTH * 16 + 64];
        size_t at = 0;
        for (int level = 0; level < DEPTH; ++level)
        {
            at += (size_t)snprintf(text + at, sizeof(text) - at, "%s\\x{\n", prose ? "Text\n" : "");
        }
        at += (size_t)snprintf(text + at, sizeof(text) - at, "End\n");
        for (int level = 0; level < DEPTH; ++level)
        {
            text[at++] = '}';
            text[at] = '\n';
            at += !closed || level == DEPTH - 1;
        }
        const clock_t started = clock();
        const corpus_case expect = {"nested standalone", NULL, false,
                                    LITRYN_SYNTAX_STANDALONE_CONSTRUCT, closed ? 1 : DEPTH};
        CHECK(parse_bytes(text, at, &expect));
        printf("nested standalone prose=%d closed=%d depth=%d seconds=%.3f\n", prose, closed, DEPTH,
               (double)(clock() - started) / CLOCKS_PER_SEC);
    }
    /* The memo's verdicts are the fresh look ahead's: prose, comments, a paragraph going on after a
     * command and a construct with text after it, nested twelve deep, the same tree both ways. */
    char text[4096];
    size_t at = 0;
    static const char *const levels[] = {"Text\n\\x{\n", "Text\n-- note\n\\x{\n",
                                         "Text \\y{z} more\n\\x{\n", "Text\n\\y{z} tail\n\\x{\n"};
    for (int level = 0; level < 12; ++level)
    {
        at += (size_t)snprintf(text + at, sizeof(text) - at, "%s", levels[level % 4]);
    }
    at += (size_t)snprintf(text + at, sizeof(text) - at, "End\n");
    for (int level = 0; level < 12; ++level)
    {
        at += (size_t)snprintf(text + at, sizeof(text) - at, "}\nAfter %d\n", level);
    }
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *trees[2] = {NULL, NULL};
    CHECK(litryn_source_create(litryn_allocator_system(), text, at, &source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
    for (int k = 0; k < 2; ++k)
    {
        CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &trees[k]) == LITRYN_OK);
        trees[k]->test_disable_lookahead_memo = k == 1;
        CHECK(parse_existing(trees[k], tokens, source, text, at));
    }
    CHECK(test_syntax_equal(trees[0], trees[1]) &&
          count_kind(trees[0], LITRYN_SYNTAX_STANDALONE_CONSTRUCT) == 12);
    litryn_syntax_tree_destroy(trees[0]);
    litryn_syntax_tree_destroy(trees[1]);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return true;
}

static bool inline_adversarial(void)
{
    const size_t length = 64u * 1024u;
    const size_t dense_length = 8u * 1024u;
    const litryn_allocator allocator = litryn_allocator_system();
    unsigned char *bytes = NULL;
    void *memory = NULL;
    CHECK(litryn_allocate(allocator, length + 3u, 1, &memory) == LITRYN_OK);
    bytes = memory;
    memset(bytes, 'x', length);
    CHECK(parse_bytes(bytes, length, NULL));
    bytes[0] = '`';
    CHECK(parse_bytes(bytes, length, NULL));
    for (size_t i = 0; i < length; ++i)
    {
        bytes[i] = i % 5u < 2u ? '`' : 'x';
    }
    CHECK(parse_bytes(bytes, length, NULL));
    for (size_t i = 0; i < length; ++i)
    {
        bytes[i] = i % 4u == 0 ? '$' : i % 4u == 1 ? '5' : ' ';
    }
    CHECK(parse_bytes(bytes, length, NULL));
    for (size_t i = 0; i < length; ++i)
    {
        bytes[i] = i % 3u == 0 ? '\\' : i % 3u == 1 ? '@' : 'x';
    }
    CHECK(parse_bytes(bytes, length, NULL));
    for (size_t i = 0; i < dense_length; ++i)
    {
        bytes[i] = i % 4u == 0 ? '*' : i % 4u == 1 ? 'a' : ' ';
    }
    CHECK(parse_bytes(bytes, dense_length, NULL));
    for (size_t i = 0; i < dense_length; ++i)
    {
        bytes[i] = i % 6u < 2u ? '*' : i % 6u == 2 ? 'a' : ' ';
    }
    CHECK(parse_bytes(bytes, dense_length, NULL));
    memset(bytes, '*', length);
    CHECK(parse_bytes(bytes, length, NULL));
    for (size_t i = 0; i < length; ++i)
    {
        bytes[i] = (unsigned char)(i % 5u < 3u ? '*' : i % 5u == 3 ? 0xff : '.');
    }
    CHECK(parse_bytes(bytes, length, NULL));
    litryn_deallocate(allocator, bytes, length + 3u, 1);
    return true;
}

static size_t semantic_child(const litryn_syntax_tree *tree, size_t parent, size_t ordinal)
{
    for (size_t child = test_syntax_record(tree, parent).first_child; child != LITRYN_SYNTAX_NONE;
         child = test_syntax_record(tree, child).next_sibling)
    {
        const litryn_syntax_kind kind = test_syntax_record(tree, child).info.kind;
        if (kind == LITRYN_SYNTAX_TRIVIA || kind == LITRYN_SYNTAX_COMMENT ||
            kind == LITRYN_SYNTAX_TOKEN || kind == LITRYN_SYNTAX_OPERATOR)
        {
            continue;
        }
        if (ordinal == 0)
        {
            return child;
        }
        --ordinal;
    }
    return LITRYN_SYNTAX_NONE;
}

static bool expression_shapes(void)
{
    const unsigned char bytes[] =
        "\\x(x: -(1) + 2 * 3, y: 1 - 2 - 3, z: 1 + 2 * 3)\n\\warning{Body}";
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *tree = NULL;
    size_t construct;
    size_t arguments;
    size_t binding;
    size_t expression;
    CHECK(litryn_source_create(litryn_allocator_system(), bytes, sizeof(bytes) - 1, &source) ==
          LITRYN_OK);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &tree) == LITRYN_OK);
    CHECK(parse_existing(tree, tokens, source, bytes, sizeof(bytes) - 1));
    construct = semantic_child(tree, tree->root, 0);
    if (construct != LITRYN_SYNTAX_NONE &&
        test_syntax_record(tree, construct).info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT)
    {
        construct = semantic_child(tree, construct, 0);
    }
    CHECK(construct != LITRYN_SYNTAX_NONE &&
          test_syntax_record(tree, construct).info.kind == LITRYN_SYNTAX_CONSTRUCT);
    arguments = semantic_child(tree, construct, 1);
    CHECK(arguments != LITRYN_SYNTAX_NONE &&
          test_syntax_record(tree, arguments).info.kind == LITRYN_SYNTAX_ARGUMENTS);
    binding = semantic_child(tree, arguments, 0);
    CHECK(binding != LITRYN_SYNTAX_NONE);
    expression = semantic_child(tree, binding, 1);
    CHECK(expression != LITRYN_SYNTAX_NONE &&
          test_syntax_record(tree, expression).info.kind == LITRYN_SYNTAX_BINARY);
    {
        const size_t left = semantic_child(tree, expression, 0);
        const size_t right = semantic_child(tree, expression, 1);
        size_t call;
        CHECK(left != LITRYN_SYNTAX_NONE &&
              test_syntax_record(tree, left).info.kind == LITRYN_SYNTAX_UNARY);
        CHECK(right != LITRYN_SYNTAX_NONE &&
              test_syntax_record(tree, right).info.kind == LITRYN_SYNTAX_BINARY);
        call = semantic_child(tree, left, 0);
        CHECK(call != LITRYN_SYNTAX_NONE &&
              test_syntax_record(tree, call).info.kind == LITRYN_SYNTAX_GROUP);
        CHECK(test_syntax_record(tree, semantic_child(tree, call, 0)).info.kind ==
              LITRYN_SYNTAX_INTEGER);
    }
    binding = semantic_child(tree, arguments, 1);
    expression = semantic_child(tree, binding, 1);
    CHECK(test_syntax_record(tree, semantic_child(tree, expression, 0)).info.kind ==
          LITRYN_SYNTAX_BINARY);
    CHECK(test_syntax_record(tree, semantic_child(tree, expression, 1)).info.kind ==
          LITRYN_SYNTAX_INTEGER);
    binding = semantic_child(tree, arguments, 2);
    expression = semantic_child(tree, binding, 1);
    CHECK(test_syntax_record(tree, semantic_child(tree, expression, 0)).info.kind ==
          LITRYN_SYNTAX_INTEGER);
    CHECK(test_syntax_record(tree, semantic_child(tree, expression, 1)).info.kind ==
          LITRYN_SYNTAX_BINARY);
    for (size_t i = 0; i < litryn_syntax_tree_node_count(tree); ++i)
    {
        if (test_syntax_record(tree, i).info.kind == LITRYN_SYNTAX_CONTENT)
        {
            const size_t parent = test_syntax_record(tree, i).parent;
            CHECK(parent != LITRYN_SYNTAX_NONE &&
                  test_syntax_record(tree, parent).info.kind == LITRYN_SYNTAX_CONSTRUCT);
        }
    }
    litryn_syntax_tree_destroy(tree);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return true;
}

static size_t child_kind(const litryn_syntax_tree *tree, size_t parent, litryn_syntax_kind kind,
                         size_t ordinal)
{
    for (size_t child = test_syntax_record(tree, parent).first_child; child != LITRYN_SYNTAX_NONE;
         child = test_syntax_record(tree, child).next_sibling)
    {
        if (test_syntax_record(tree, child).info.kind != kind)
        {
            continue;
        }
        if (ordinal == 0)
        {
            return child;
        }
        --ordinal;
    }
    return LITRYN_SYNTAX_NONE;
}

static size_t subtree_kind_count(const litryn_syntax_tree *tree, size_t root,
                                 litryn_syntax_kind kind)
{
    const litryn_syntax_record *record =
        litryn_syntax_record_at(tree, litryn_syntax_entry(tree, root));
    size_t count = 0;
    for (size_t i = root; i < root + record->as.node.nodes; ++i)
    {
        if (test_syntax_record(tree, i).info.kind == kind)
        {
            ++count;
        }
    }
    return count;
}

static size_t kind_node(const litryn_syntax_tree *tree, litryn_syntax_kind kind, size_t ordinal)
{
    for (size_t i = 0; i < litryn_syntax_tree_node_count(tree); ++i)
    {
        if (test_syntax_record(tree, i).info.kind != kind)
        {
            continue;
        }
        if (ordinal == 0)
        {
            return i;
        }
        --ordinal;
    }
    return LITRYN_SYNTAX_NONE;
}

static bool formatting_shapes(void)
{
    const corpus_case cases[] = {
        CASE("nested wrappers", "\\strong{outer \\emph{inner} outer}", false, EMPHASIS, 1),
        /* An inline body ends before its paragraph's blank line: missing closer, stray `}`. */
        CASE("wrapper ends at its paragraph", "\\strong{first\n\nsecond}", true, BLANK_LINE, 1),
        CASE("opaque Lua within wrapper", "\\strong{\\lua{return '}'} tail}", false, LUA, 1),
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        CHECK(parse_bytes(cases[i].text, strlen(cases[i].text), &cases[i]));
    return true;
}

static bool formatting_recovery(void)
{
    const unsigned char bytes[] = "\\strong{before \\emph{kept}";
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *tree = NULL;
    size_t missing_count = 0;
    CHECK(litryn_source_create(litryn_allocator_system(), bytes, sizeof(bytes) - 1, &source) ==
          LITRYN_OK);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &tree) == LITRYN_OK);
    CHECK(parse_existing(tree, tokens, source, bytes, sizeof(bytes) - 1));
    CHECK(count_kind(tree, LITRYN_SYNTAX_EMPHASIS) == 1);
    CHECK(count_kind(tree, LITRYN_SYNTAX_STRONG) == 1);
    CHECK(count_kind(tree, LITRYN_SYNTAX_PARAGRAPH) == 1);
    CHECK(litryn_syntax_tree_diagnostic_count(tree) == 1);
    const size_t strong = kind_node(tree, LITRYN_SYNTAX_STRONG, 0);
    const size_t em = child_kind(tree, strong, LITRYN_SYNTAX_EMPHASIS, 0);
    CHECK(em != LITRYN_SYNTAX_NONE);
    CHECK(test_syntax_record(tree, em).info.start == 15 &&
          test_syntax_record(tree, em).info.length == 11);
    CHECK(subtree_kind_count(tree, em, LITRYN_SYNTAX_MISSING) == 0);
    for (size_t i = 0; i < litryn_syntax_tree_node_count(tree); ++i)
    {
        const litryn_syntax_node_info info = test_syntax_record(tree, i).info;
        if (info.kind != LITRYN_SYNTAX_MISSING)
        {
            continue;
        }
        if (info.expected == LITRYN_SYNTAX_EXPECT_BYTE && info.expected_byte == '}')
        {
            CHECK(info.length == 0);
            ++missing_count;
        }
    }
    CHECK(missing_count == 1);
    CHECK(test_syntax_record(tree, child_kind(tree, kind_node(tree, LITRYN_SYNTAX_STRONG, 0),
                                              LITRYN_SYNTAX_MISSING, 0))
              .info.expected_byte == '}');
    litryn_syntax_tree_destroy(tree);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return true;
}

static bool content_flow_shapes(void)
{
    {
        const unsigned char bytes[] = "Hello \\strong{Litryn — café λ 😀 *.\n\n\\paragraph{}\ntest";
        litryn_source *source = NULL;
        litryn_token_stream *tokens = NULL;
        litryn_syntax_tree *tree = NULL;
        CHECK(litryn_source_create(litryn_allocator_system(), bytes, sizeof(bytes) - 1, &source) ==
              LITRYN_OK);
        CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &tree) == LITRYN_OK);
        CHECK(parse_existing(tree, tokens, source, bytes, sizeof(bytes) - 1));
        /* Unclosed, the inline body ends before its paragraph's blank line (FRONTEND "Unclosed
         * inline bodies"): its closer is missing at that line's end, and what follows keeps its
         * own paragraphs. */
        const size_t line_end =
            (size_t)((const unsigned char *)memchr(bytes, '\n', sizeof(bytes)) - bytes);
        const size_t paragraph = child_kind(tree, tree->root, LITRYN_SYNTAX_PARAGRAPH, 0);
        const size_t strong = child_kind(tree, paragraph, LITRYN_SYNTAX_STRONG, 0);
        CHECK(paragraph != LITRYN_SYNTAX_NONE && strong != LITRYN_SYNTAX_NONE);
        CHECK(child_kind(tree, tree->root, LITRYN_SYNTAX_PARAGRAPH, 1) != LITRYN_SYNTAX_NONE);
        CHECK(test_syntax_record(tree, strong).info.start == 6 &&
              test_syntax_record(tree, strong).info.length == line_end - 6);
        CHECK(subtree_kind_count(tree, strong, LITRYN_SYNTAX_MISSING) == 1);
        const size_t missing = child_kind(tree, strong, LITRYN_SYNTAX_MISSING, 0);
        CHECK(test_syntax_record(tree, missing).info.start == line_end &&
              test_syntax_record(tree, missing).info.length == 0);
        CHECK(litryn_syntax_tree_diagnostic_count(tree) == 1);
        litryn_syntax_tree_destroy(tree);
        litryn_token_stream_destroy(tokens);
        litryn_source_destroy(source);
    }
    {
        const unsigned char bytes[] = "Before\\paragraph{}After\\paragraph{inline \\strong{yes}}";
        litryn_source *source = NULL;
        litryn_token_stream *tokens = NULL;
        litryn_syntax_tree *tree = NULL;
        CHECK(litryn_source_create(litryn_allocator_system(), bytes, sizeof(bytes) - 1, &source) ==
              LITRYN_OK);
        CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &tree) == LITRYN_OK);
        CHECK(parse_existing(tree, tokens, source, bytes, sizeof(bytes) - 1));
        CHECK(litryn_syntax_tree_diagnostic_count(tree) == 0);
        const size_t first = child_kind(tree, tree->root, LITRYN_SYNTAX_PARAGRAPH, 0);
        CHECK(first != LITRYN_SYNTAX_NONE);
        CHECK(test_syntax_record(tree, first).info.start == 0 &&
              test_syntax_record(tree, first).info.length == sizeof(bytes) - 1);
        CHECK(child_kind(tree, tree->root, LITRYN_SYNTAX_PARAGRAPH, 1) == LITRYN_SYNTAX_NONE);
        const size_t first_command = child_kind(tree, first, LITRYN_SYNTAX_CONSTRUCT, 0);
        const size_t second_command = child_kind(tree, first, LITRYN_SYNTAX_CONSTRUCT, 1);
        CHECK(test_syntax_record(tree, first_command).info.start == 6 &&
              test_syntax_record(tree, first_command).info.length == 12);
        CHECK(test_syntax_record(tree, second_command).info.start == 23 &&
              test_syntax_record(tree, second_command).info.length == 31);
        CHECK(subtree_kind_count(tree, second_command, LITRYN_SYNTAX_STRONG) == 1);
        litryn_syntax_tree_destroy(tree);
        litryn_token_stream_destroy(tokens);
        litryn_source_destroy(source);
    }
    {
        const unsigned char bytes[] = "\\document\nBefore\\paragraph{}After ";
        litryn_source *source = NULL;
        litryn_token_stream *tokens = NULL;
        litryn_syntax_tree *tree = NULL;
        CHECK(litryn_source_create(litryn_allocator_system(), bytes, sizeof(bytes) - 1, &source) ==
              LITRYN_OK);
        CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &tree) == LITRYN_OK);
        CHECK(parse_existing(tree, tokens, source, bytes, sizeof(bytes) - 1));
        CHECK(litryn_syntax_tree_diagnostic_count(tree) == 0);
        const size_t body = tree->root;
        const size_t paragraph = child_kind(tree, body, LITRYN_SYNTAX_PARAGRAPH, 0);
        const size_t command = child_kind(tree, paragraph, LITRYN_SYNTAX_CONSTRUCT, 0);
        CHECK(test_syntax_record(tree, paragraph).info.start == 10 &&
              test_syntax_record(tree, paragraph).info.length == 24);
        CHECK(test_syntax_record(tree, command).info.start == 16 &&
              test_syntax_record(tree, command).info.length == 12);
        CHECK(child_kind(tree, body, LITRYN_SYNTAX_PARAGRAPH, 1) == LITRYN_SYNTAX_NONE);
        litryn_syntax_tree_destroy(tree);
        litryn_token_stream_destroy(tokens);
        litryn_source_destroy(source);
    }
    {
        const unsigned char bytes[] = "\\strong{before \\paragraph{kept} after}";
        litryn_source *source = NULL;
        litryn_token_stream *tokens = NULL;
        litryn_syntax_tree *tree = NULL;
        CHECK(litryn_source_create(litryn_allocator_system(), bytes, sizeof(bytes) - 1, &source) ==
              LITRYN_OK);
        CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &tree) == LITRYN_OK);
        CHECK(parse_existing(tree, tokens, source, bytes, sizeof(bytes) - 1));
        const size_t strong = kind_node(tree, LITRYN_SYNTAX_STRONG, 0);
        const size_t block = child_kind(tree, strong, LITRYN_SYNTAX_CONSTRUCT, 0);
        CHECK(strong != LITRYN_SYNTAX_NONE && block != LITRYN_SYNTAX_NONE);
        CHECK(test_syntax_record(tree, strong).info.start == 0 &&
              test_syntax_record(tree, strong).info.length == sizeof(bytes) - 1);
        CHECK(child_kind(tree, strong, LITRYN_SYNTAX_MISSING, 0) == LITRYN_SYNTAX_NONE);
        CHECK(test_syntax_record(tree, block).info.start == 15 &&
              test_syntax_record(tree, block).info.length == 16);
        CHECK(count_kind(tree, LITRYN_SYNTAX_MISSING) == 0);
        CHECK(litryn_syntax_tree_diagnostic_count(tree) == 0);
        const size_t tail = child_kind(tree, strong, LITRYN_SYNTAX_RAW_CONTENT, 1);
        CHECK(test_syntax_record(tree, tail).info.start == 31 &&
              test_syntax_record(tree, tail).info.length == 6);
        CHECK(subtree_kind_count(tree, strong, LITRYN_SYNTAX_STANDALONE_CONSTRUCT) == 0);
        litryn_syntax_tree_destroy(tree);
        litryn_token_stream_destroy(tokens);
        litryn_source_destroy(source);
    }
    return true;
}

static bool inline_flow_continuation(void)
{
    const char *commands[] = {"\\format{inside}", "\\widget{inside}"};
    const char *newlines[] = {"\n", "\r\n", "\r"};
    for (size_t c = 0; c < 2; ++c)
        for (size_t n = 0; n < 3; ++n)
        {
            char bytes[100];
            const int length = snprintf(bytes, sizeof(bytes), "\\strong{before%s%s%safter}",
                                        newlines[n], commands[c], newlines[n]);
            CHECK(length > 0 && (size_t)length < sizeof(bytes));
            litryn_source *source = NULL;
            litryn_token_stream *tokens = NULL;
            litryn_syntax_tree *tree = NULL;
            CHECK(fragmented_source((const unsigned char *)bytes, (size_t)length, 1, &source));
            CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
            CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &tree) == LITRYN_OK);
            CHECK(parse_existing(tree, tokens, source, bytes, (size_t)length));
            CHECK(litryn_syntax_tree_diagnostic_count(tree) == 0);
            CHECK(count_kind(tree, LITRYN_SYNTAX_PARAGRAPH) == (c == 0 ? 1u : 2u));
            CHECK(count_kind(tree, LITRYN_SYNTAX_SOFT_NEWLINE) == (c == 0 ? 2u : 1u));
            const size_t strong = kind_node(tree, LITRYN_SYNTAX_STRONG, 0);
            const size_t command =
                c == 0 ? child_kind(tree, strong, LITRYN_SYNTAX_CONSTRUCT, 0)
                       : child_kind(tree,
                                    child_kind(tree, strong, LITRYN_SYNTAX_STANDALONE_CONSTRUCT, 0),
                                    LITRYN_SYNTAX_CONSTRUCT, 0);
            CHECK(test_syntax_record(tree, command).info.start == 14 + strlen(newlines[n]));
            CHECK(test_syntax_record(tree, command).info.length == strlen(commands[c]));
            litryn_syntax_tree_destroy(tree);
            litryn_token_stream_destroy(tokens);
            litryn_source_destroy(source);
        }
    return true;
}

static bool flow_allocation_failures(void)
{
    const char *tails[] = {"\\paragraph{kept}}",
                           "\n= retained heading\n}",
                           "\\heading(level: 2, level: ){\\emph{kept}}}",
                           "\\strong(bad: 1){before \\paragraph{kept} after}}",
                           "\\strong{before \\emph{kept}",
                           "before\n\\format{inside}\nafter}",
                           "\\emph(\n-- [header] \n\n){kept}}",
                           "\\space(\r\n)kept}",
                           "\\pair{}{B}\\strong{A}{B}}",
                           "\\lua{return 1}{Extra}}",
                           "\\pair(label: {B}){A}}"};
    /* `\pair{}{B}` and `\strong{A}{B}` each leave a bare group, as `\lua{…}{Extra}` does. */
    const size_t issues[] = {0, 0, 1, 1, 2, 0, 0, 0, 2, 1, 1};
    for (size_t shape = 0; shape < sizeof(tails) / sizeof(tails[0]); ++shape)
    {
        /* Vary node alignment so each invalid child can begin at a vector-growth
         * boundary, not merely fail after its owner has already been allocated: one
         * escape node per step. */
        for (size_t padding = 0; padding < 64; ++padding)
        {
            unsigned char bytes[256] = "\\strong{";
            size_t length = strlen((const char *)bytes);
            for (size_t i = 0; i < padding; ++i)
            {
                memcpy(bytes + length, "\\{", 2);
                length += 2;
            }
            CHECK(strlen(tails[shape]) <= sizeof(bytes) - length);
            memcpy(bytes + length, tails[shape], strlen(tails[shape]));
            length += strlen(tails[shape]);
            litryn_source *source = NULL;
            litryn_token_stream *tokens = NULL;
            litryn_syntax_tree *tree = NULL;
            test_allocator_state state = {0};
            CHECK(litryn_source_create(litryn_allocator_system(), bytes, length, &source) ==
                  LITRYN_OK);
            CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
            CHECK(litryn_token_stream_lex(tokens, source, litryn_source_revision(source)) ==
                  LITRYN_OK);
            CHECK(litryn_syntax_tree_create(test_allocator_make(&state), &tree) == LITRYN_OK);
            bool completed = false;
            for (size_t nth = 1; nth < 128; ++nth)
            {
                litryn_syntax_tree before;
                memcpy(&before, tree, sizeof(before));
                const size_t live = state.live_count;
                state.fail_on_attempt = state.attempts + nth;
                const litryn_result result =
                    litryn_syntax_tree_parse(tree, source, tokens, litryn_source_revision(source));
                state.fail_on_attempt = 0;
                if (result == LITRYN_OK)
                {
                    CHECK(test_syntax_check(tree, source, tokens, bytes, length));
                    CHECK(litryn_syntax_tree_diagnostic_count(tree) == issues[shape]);
                    completed = true;
                    break;
                }
                CHECK(result == LITRYN_ERROR_OUT_OF_MEMORY);
                CHECK(memcmp(&before, tree, sizeof(before)) == 0);
                CHECK(state.live_count == live && !state.metadata_error);
            }
            CHECK(completed);
            litryn_syntax_tree_destroy(tree);
            CHECK(state.live_count == 0 && !state.metadata_error);
            litryn_token_stream_destroy(tokens);
            litryn_source_destroy(source);
        }
    }
    return true;
}

/* A builder of many blocks (the parser's records are kept in blocks of 128, litryn_syntax_table):
 * calls with errors in each block, standalone constructs a paragraph looks ahead at and rolls back,
 * nested groups; every allocation failure leaves the tree as it was and nothing live, and the
 * parse that succeeds is the full oracle's, its diagnostics every one written. The stream is on
 * the tree's allocator, so the tree's token ledger shares the stream's blocks. */
static bool builder_blocks(void)
{
    unsigned char bytes[8192];
    size_t length = 0;
    for (size_t i = 0; i < 24; ++i)
    {
        const int n = snprintf((char *)bytes + length, sizeof(bytes) - length,
                               "\\a(x: %zu, y: (1in + 2pt) / 2, z: ){word \\emph{nested %zu}}\n"
                               "Text \\b{in prose}\n\\c(k: [1, 2, 3])\n\n",
                               i, i);
        CHECK(n > 0 && (size_t)n < sizeof(bytes) - length);
        length += (size_t)n;
    }
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *tree = NULL;
    test_allocator_state state = {0};
    CHECK(litryn_source_create(litryn_allocator_system(), bytes, length, &source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(test_allocator_make(&state), &tokens) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, source, litryn_source_revision(source)) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(test_allocator_make(&state), &tree) == LITRYN_OK);
    bool completed = false;
    size_t failures = 0;
    for (size_t nth = 1; nth < 4096 && !completed; ++nth)
    {
        litryn_syntax_tree before;
        memcpy(&before, tree, sizeof(before));
        const size_t live = state.live_count;
        state.fail_on_attempt = state.attempts + nth;
        const litryn_result result =
            litryn_syntax_tree_parse(tree, source, tokens, litryn_source_revision(source));
        state.fail_on_attempt = 0;
        if (result == LITRYN_OK)
        {
            CHECK(test_syntax_check(tree, source, tokens, bytes, length));
            CHECK(litryn_syntax_tree_node_count(tree) > 4 * 128 &&
                  litryn_syntax_tree_diagnostic_count(tree) == 24);
            completed = true;
            break;
        }
        ++failures;
        CHECK(result == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(memcmp(&before, tree, sizeof(before)) == 0);
        CHECK(state.live_count == live && !state.metadata_error);
    }
    CHECK(completed && failures > 8);
    litryn_token_stream_destroy(tokens);
    /* The tree's ledger outlives the stream whose blocks it shares: its tokens still cover every
     * byte in order. */
    size_t covered = 0;
    for (size_t i = 0; i < litryn_syntax_tree_ledger_count(tree); ++i)
    {
        litryn_token token = {0};
        CHECK(litryn_syntax_tree_ledger_token(tree, i, &token) == LITRYN_OK &&
              token.start == covered);
        covered += token.length;
    }
    CHECK(covered == length);
    litryn_syntax_tree_destroy(tree);
    CHECK(state.live_count == 0 && !state.metadata_error);
    litryn_source_destroy(source);
    puts("PASS builder blocks: many blocks, roll backs, every allocation failure clean");
    return true;
}

static bool escape_shapes(void)
{
    const unsigned char bytes[] = "\\9 \\\xc3\xa9 trailing \\";
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *tree = NULL;
    CHECK(litryn_source_create(litryn_allocator_system(), bytes, sizeof(bytes) - 1, &source) ==
          LITRYN_OK);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &tree) == LITRYN_OK);
    CHECK(parse_existing(tree, tokens, source, bytes, sizeof(bytes) - 1));
    CHECK(count_kind(tree, LITRYN_SYNTAX_PROSE_ESCAPE) == 3);
    CHECK(test_syntax_record(tree, kind_node(tree, LITRYN_SYNTAX_PROSE_ESCAPE, 0)).info.length ==
          2);
    CHECK(test_syntax_record(tree, kind_node(tree, LITRYN_SYNTAX_PROSE_ESCAPE, 1)).info.length ==
          2);
    CHECK(test_syntax_record(tree, kind_node(tree, LITRYN_SYNTAX_PROSE_ESCAPE, 2)).info.length ==
          1);
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK((test_syntax_record(tree, kind_node(tree, LITRYN_SYNTAX_PROSE_ESCAPE, i)).info.flags &
               LITRYN_SYNTAX_FLAG_ERROR) != 0);
    }
    litryn_syntax_tree_destroy(tree);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return true;
}

typedef struct comment_probe
{
    const unsigned char *bytes;
    size_t length, position, peeks, advanced;
} comment_probe;

static int comment_probe_peek(void *user, size_t ahead)
{
    comment_probe *p = user;
    ++p->peeks;
    return ahead < p->length - p->position ? p->bytes[p->position + ahead] : -1;
}

static void comment_probe_advance(void *user, size_t length)
{
    comment_probe *p = user;
    p->position += length;
    p->advanced += length;
}

static bool comment_line_work(void)
{
    /* LANGUAGE §2: a comment ends with its line, whatever brackets it holds; the stream
     * inspects each byte once and stops before the line ending. */
    unsigned char bytes[32768];
    const size_t levels[] = {0, 1, 2, 1024, 4096};
    for (size_t sample = 0; sample < sizeof(levels) / sizeof(levels[0]); ++sample)
    {
        const size_t level = levels[sample];
        size_t at = 0;
        bytes[at++] = '-';
        bytes[at++] = '-';
        bytes[at++] = '[';
        memset(bytes + at, '=', level);
        at += level;
        bytes[at++] = '[';
        bytes[at++] = ']';
        memset(bytes + at, '=', level);
        at += level;
        bytes[at++] = ']';
        const size_t line = at;
        bytes[at++] = '\n';
        bytes[at++] = 'x';
        comment_probe probe = {bytes, at, 0, 0, 0};
        litryn_parser_comment_stream(&probe, comment_probe_peek, comment_probe_advance);
        CHECK(probe.position == line && probe.advanced == line && probe.peeks == line - 1);
        const corpus_case expected = {"bracketed line comment", NULL, false, LITRYN_SYNTAX_COMMENT,
                                      1};
        CHECK(parse_bytes(bytes, at, &expected));
        printf("comment level=%zu bytes=%zu stream_peeks=%zu advanced=%zu\n", level, at,
               probe.peeks, probe.advanced);
    }
    const char *endings[] = {"\n", "\r\n", "\r"};
    for (size_t i = 0; i < 3; ++i)
    {
        char text[80];
        const int length = snprintf(text, sizeof(text), "a%s--note%s--[=[x%s]=]C", endings[i],
                                    endings[i], endings[i]);
        litryn_source *source = NULL;
        litryn_token_stream *tokens = NULL;
        litryn_syntax_tree *tree = NULL;
        CHECK(fragmented_source((const unsigned char *)text, (size_t)length, 1, &source));
        CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &tree) == LITRYN_OK);
        CHECK(parse_existing(tree, tokens, source, text, (size_t)length));
        size_t found = 0;
        for (size_t n = 0; n < litryn_syntax_tree_node_count(tree); ++n)
        {
            litryn_syntax_node_info node;
            CHECK(litryn_syntax_tree_node(tree, n, &node) == LITRYN_OK);
            if (node.kind == LITRYN_SYNTAX_COMMENT)
            {
                CHECK(found < 2 &&
                      node.start ==
                          (found == 0 ? 1u + strlen(endings[i]) : 7u + 2u * strlen(endings[i])) &&
                      node.length == 6u);
                ++found;
            }
        }
        CHECK(found == 2 && litryn_syntax_tree_diagnostic_count(tree) == 0);
        litryn_syntax_tree_destroy(tree);
        litryn_token_stream_destroy(tokens);
        litryn_source_destroy(source);
    }
    return true;
}

static bool document_comments(void)
{
    /* FRONTEND: in code (the root, option lists and visual bodies) -- opens a comment
     * anywhere; in text only at the start of a physical line and before a space, tab,
     * line ending or end of input. Every comment ends with its line (LANGUAGE §2).
     * Text cases sit in a \story body. */
    const corpus_case cases[] = {
        {"bracket opener in code", "some--[[note]]thing", false, LITRYN_SYNTAX_COMMENT, 1},
        {"bracket opener ends with its line", "\\x(n: 3 --[[note\n]] mm)", true,
         LITRYN_SYNTAX_COMMENT, 1},
        {"bracket opener in text is prose", "\\story{\n--[[note]]\nthing}", false,
         LITRYN_SYNTAX_COMMENT, 0},
        {"mid-line bracket is prose", "\\story{some--[[note]]thing}", false, LITRYN_SYNTAX_COMMENT,
         0},
        {"blank line after bracket splits", "\\story{a\n-- [[\n\n]]b}", false,
         LITRYN_SYNTAX_PARAGRAPH, 2},
        {"comment-only", " -- note\n-- [x]\n", false, LITRYN_SYNTAX_PARAGRAPH, 0},
        {"soft comment line", "Hello\n-- note\nworld.", false, LITRYN_SYNTAX_PARAGRAPH, 1},
        {"blank barrier", "Hello\n\n-- note\nworld.", false, LITRYN_SYNTAX_PARAGRAPH, 2},
        {"indented comment line", "Text\n\t -- note\nmore", false, LITRYN_SYNTAX_COMMENT, 1},
        {"BOM line start", "\xef\xbb\xbf-- note\nText", false, LITRYN_SYNTAX_COMMENT, 1},
        {"dashes inside a comment", "--[[a]] -- b", false, LITRYN_SYNTAX_COMMENT, 1},
        {"trailing comment after code", "\\let(ink: 1mm)   -- note\n", false, LITRYN_SYNTAX_COMMENT,
         1},
        {"comment in a visual body", "\\page{\n  \\frame(x: 1mm) -- note\n}", false,
         LITRYN_SYNTAX_COMMENT, 1},
        {"text inside a visual body", "\\page{\\story{x -- y}}", false, LITRYN_SYNTAX_COMMENT, 0},
        {"shell flag", "\\story{Run tool --help today.}", false, LITRYN_SYNTAX_COMMENT, 0},
        {"prose double hyphen", "\\story{A -- B}", false, LITRYN_SYNTAX_COMMENT, 0},
        {"text needs a space", "\\story{a\n--note\nb}", false, LITRYN_SYNTAX_COMMENT, 0},
        {"text line comment", "\\story{a\n-- note\nb}", false, LITRYN_SYNTAX_COMMENT, 1},
        {"name boundary", "\\newline--note", false, LITRYN_SYNTAX_NEWLINE, 1},
        {"name boundary prose", "\\story{\\newline--note}", false, LITRYN_SYNTAX_COMMENT, 0},
        {"inside options", "\\strong(\n--note\n){A}", false, LITRYN_SYNTAX_STRONG, 1},
        {"comment ends command", "\\strong\n--note\n(){A}", true, LITRYN_SYNTAX_STRONG, 1},
        {"comment before options", "\\newline\n-- note\n()", false, LITRYN_SYNTAX_ARGUMENTS, 0},
        {"bracket opener owns no closer", "--[==[ } ]=]", false, LITRYN_SYNTAX_COMMENT, 1},
        {"old slash", "// note\n/* text */", false, LITRYN_SYNTAX_COMMENT, 0},
        {"old value block", "\\x(n: 3 /*note*/)", true, LITRYN_SYNTAX_COMMENT, 0},
        {"old value line", "\\x(n: 3 //note\n)", true, LITRYN_SYNTAX_COMMENT, 0},
        {"prose quote", "\\story{\"a--note\nB\"}", false, LITRYN_SYNTAX_COMMENT, 0},
        {"escaped", "\\--[[note]]", false, LITRYN_SYNTAX_COMMENT, 0},
        {"bounded options", "= A\\strong(\n--[[\n]]){B}\nC", true, LITRYN_SYNTAX_STRONG, 1},
        {"bounded bracket", "= A\n--[=[\n}\nC", true, LITRYN_SYNTAX_COMMENT, 1},
        {"qualified name", "\\vendor.aspect-ratio\n--comment\n{}", false, LITRYN_SYNTAX_CONSTRUCT,
         1},
        {"atom header", "\\newline(\n--empty\n)", false, LITRYN_SYNTAX_ARGUMENTS, 1},
        {"atom header barrier", "\\newline\n-- note\n\n()", false, LITRYN_SYNTAX_ARGUMENTS, 0},
        {"line owns closer", "\\strong{text\n-- note}", true, LITRYN_SYNTAX_MISSING, 1},
        {"mid-line dashes keep closer", "\\strong{text -- note}", false, LITRYN_SYNTAX_COMMENT, 0},
        {"comment line before closer", "\\strong{text\n-- [note]\n}", false, LITRYN_SYNTAX_STRONG,
         1},
        {"Lua shields", "\\lua{local s = '--[[note]]'; -- comment\n return s}", false,
         LITRYN_SYNTAX_COMMENT, 0},
        {"escaped slash before dashes", "\\story{\\\\--note}", false, LITRYN_SYNTAX_COMMENT, 0},
        {"option unit trivia",
         "\\card(\n--option\nbody: Content, size: 3\n-- [n]\nmm){\\call(body)}", true,
         LITRYN_SYNTAX_COMMENT, 2},
        {"option valid trivia",
         "\\card(\n--option\nbody: Content, size: 3mm\n-- [n]\n){\\call(body)}", false,
         LITRYN_SYNTAX_COMMENT, 2},
        {"mid-line option comment", "\\x(n: 3 -- note\n)", false, LITRYN_SYNTAX_COMMENT, 1},
        {"string shields", "\\x(text: \"--[[note]]\")", false, LITRYN_SYNTAX_COMMENT, 0},
        {"separate units", "\\x(n: 3\n-- [note]\nmm)", true, LITRYN_SYNTAX_COMMENT, 1},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        CHECK(parse_bytes(cases[i].text, strlen(cases[i].text), &cases[i]));

    /* Between the parts of a body that holds no text all is code, and nothing is a Text or a space
     * of one; what a part holds is its own. In every other body only a comment on a line of its own
     * is one (LANGUAGE §2). */
    static const char *const parts[] = {"page",  "spread",    "group",   "artwork",
                                        "list",  "table",     "figure",  "path",
                                        "union", "intersect", "subtract"};
    static const char *const texts[] = {"paginate", "story", "frame",   "item",     "row",
                                        "cell",     "quote", "caption", "footnote", "mine"};
    for (size_t i = 0; i < sizeof(parts) / sizeof(*parts) + sizeof(texts) / sizeof(*texts); ++i)
    {
        const bool code = i < sizeof(parts) / sizeof(*parts);
        const char *name = code ? parts[i] : texts[i - sizeof(parts) / sizeof(*parts)];
        char text[160];
        snprintf(text, sizeof(text),
                 "\\story{\\%s{ -- a\n\\x{One -- b} -- c\n  \\x{Two}--d\n--e\n-- f\n}}", name);
        const corpus_case comments = {name, text, false, LITRYN_SYNTAX_COMMENT, code ? 5 : 1};
        CHECK(parse_bytes(text, strlen(text), &comments));
        const corpus_case spaces = {name, text, false, LITRYN_SYNTAX_SOFT_NEWLINE, 0};
        CHECK(!code || parse_bytes(text, strlen(text), &spaces));
    }
    return true;
}

static bool inline_maths(void)
{
    /* FRONTEND: \( opens maths read in backslash pairs with nested braces; the first
     * unpaired \) closes it. Unterminated maths stops before a blank line, end of
     * input or an unmatched } and is diagnosed. */
    const corpus_case cases[] = {
        {"simple", "\\story{Area \\(a^2 + b^2\\) now.}", false, LITRYN_SYNTAX_MATH, 1},
        {"payload", "\\story{\\(x\\)}", false, LITRYN_SYNTAX_MATH_PAYLOAD, 1},
        {"pairs", "\\story{\\(x \\\\ y\\)}", false, LITRYN_SYNTAX_MATH, 1},
        {"paired backslash before paren", "\\story{\\(a\\\\)b\\)}", false, LITRYN_SYNTAX_MATH, 1},
        {"braces nest", "\\story{\\(\\frac{a}{b}\\)}", false, LITRYN_SYNTAX_MATH, 1},
        {"two", "\\story{\\(a\\) and \\(b\\)}", false, LITRYN_SYNTAX_MATH, 2},
        {"empty", "\\story{\\(\\)}", false, LITRYN_SYNTAX_MATH_PAYLOAD, 0},
        {"line break inside", "\\story{\\(a +\nb\\)}", false, LITRYN_SYNTAX_MATH, 1},
        {"unterminated keeps body", "\\story{a \\(x + y} after", true, LITRYN_SYNTAX_CONTENT, 1},
        {"blank line ends", "\\story{a \\(x\n\nb}", true, LITRYN_SYNTAX_PARAGRAPH, 2},
        {"end of input", "\\story{a \\(x", true, LITRYN_SYNTAX_MATH, 1},
        {"escaped backslash is not maths", "\\story{\\\\(plain)}", false, LITRYN_SYNTAX_MATH, 0},
        {"comment dashes inside", "\\story{\\(a -- b\\)}", false, LITRYN_SYNTAX_COMMENT, 0},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        CHECK(parse_bytes(cases[i].text, strlen(cases[i].text), &cases[i]));
    return true;
}

static bool prose_scripts(void)
{
    /* FRONTEND: ^ and _ make a script only directly before {...}; otherwise text. */
    const corpus_case cases[] = {
        {"superscript", "\\story{1^{st} place}", false, LITRYN_SYNTAX_SUPERSCRIPT, 1},
        {"subscript", "\\story{H_{2}O}", false, LITRYN_SYNTAX_SUBSCRIPT, 1},
        {"formatted body", "\\story{x^{\\emph{n}}}", false, LITRYN_SYNTAX_EMPHASIS, 1},
        {"bare is text", "\\story{H_2O and m^2 and a_b}", false, LITRYN_SYNTAX_SUBSCRIPT, 0},
        {"file name is text", "\\story{field_notes.txt}", false, LITRYN_SYNTAX_SUBSCRIPT, 0},
        /* A caret that opens no script leaves its group bare, a located error. */
        {"spaced is text", "\\story{a ^ {b}}", true, LITRYN_SYNTAX_SUPERSCRIPT, 0},
        {"escaped is text", "\\story{a\\^{b}}", true, LITRYN_SYNTAX_SUPERSCRIPT, 0},
        {"escaped braces are text", "\\story{a^\\{b\\}}", false, LITRYN_SYNTAX_SUPERSCRIPT, 0},
        {"unclosed", "\\story{x^{2}", true, LITRYN_SYNTAX_SUPERSCRIPT, 1},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        CHECK(parse_bytes(cases[i].text, strlen(cases[i].text), &cases[i]));
    return true;
}

static bool table_cells(void)
{
    /* FRONTEND, LANGUAGE §8: a `|` directly in a \\row's body separates its cells; anywhere
     * else, inside \\cell{…} or any nested braces, it is text, and `\\|` writes one. */
    const corpus_case cases[] = {
        {"row cells", "\\x{\\table{\\row{a | b | c}}}", false, LITRYN_SYNTAX_CELL_SEPARATOR, 2},
        {"row on its own lines", "\\x{\\table{\n  \\row{a | b}\n  \\row{c | d}\n}}", false,
         LITRYN_SYNTAX_CELL_SEPARATOR, 2},
        {"empty cells", "\\x{\\table{\\row{|| }}}", false, LITRYN_SYNTAX_CELL_SEPARATOR, 2},
        {"cells end paragraphs", "\\x{\\table{\\row{a | b}}}", false, LITRYN_SYNTAX_PARAGRAPH, 4},
        {"a separator at a line start", "\\x{\\table{\\row{a\n| b}}}", false,
         LITRYN_SYNTAX_CELL_SEPARATOR, 1},
        {"written cell", "\\x{\\table{\\row{\\cell(span: 2){a | b} | c}}}", false,
         LITRYN_SYNTAX_CELL_SEPARATOR, 1},
        {"nested braces", "\\x{\\table{\\row{\\strong{a | b} | \\emph{c | d}}}}", false,
         LITRYN_SYNTAX_CELL_SEPARATOR, 1},
        {"escaped", "\\x{\\table{\\row{a \\| b}}}", false, LITRYN_SYNTAX_CELL_SEPARATOR, 0},
        {"escape is punctuation", "\\x{\\table{\\row{a \\| b}}}", false, LITRYN_SYNTAX_PROSE_ESCAPE,
         1},
        {"prose", "\\paginate(s){a | b}", false, LITRYN_SYNTAX_CELL_SEPARATOR, 0},
        {"another name", "\\x{\\rows{a | b}}", false, LITRYN_SYNTAX_CELL_SEPARATOR, 0},
        {"qualified", "\\x{\\house.row{a | b}}", false, LITRYN_SYNTAX_CELL_SEPARATOR, 0},
        {"options are code", "\\x{\\row(note: \"a | b\"){c}}", false, LITRYN_SYNTAX_CELL_SEPARATOR,
         0},
        {"literal body", "\\x{\\row[[a | b]]}", false, LITRYN_SYNTAX_CELL_SEPARATOR, 0},
        {"line ends in a row", "\\x{\\table{\\row{\n  a |\n  b\n}}}", false,
         LITRYN_SYNTAX_BLANK_LINE, 0},
        {"blank line in a row", "\\x{\\table{\\row{a\n\nb | c}}}", false, LITRYN_SYNTAX_BLANK_LINE,
         1},
        {"comment in a row is text", "\\x{\\row{a | b -- c | d}}", false, LITRYN_SYNTAX_COMMENT, 0},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        CHECK(parse_bytes(cases[i].text, strlen(cases[i].text), &cases[i]));
    return true;
}

static bool name_end(void)
{
    /* LANGUAGE §12 "Tokens": `()`, an empty option list, ends a name before text; `{}` after a
     * command that takes no body is a body it does not take (CONTENT_COUNT). */
    const corpus_case cases[] = {
        {"newline before letters", "\\story{a\\newline()b}", false, LITRYN_SYNTAX_CONTENT, 1},
        {"space", "\\story{a\\space()b}", false, LITRYN_SYNTAX_CONTENT, 1},
        {"empty body is a body", "\\story{a\\newline{}b}", true, LITRYN_SYNTAX_CONTENT, 2},
        {"non-empty body", "\\story{a\\newline{x}b}", true, LITRYN_SYNTAX_CONTENT, 2},
        {"commands with bodies take an empty body", "\\story{\\strong{}}", false,
         LITRYN_SYNTAX_STRONG, 1},
        {"empty options before a body", "\\story{\\strong(){w}}", false, LITRYN_SYNTAX_STRONG, 1},
        /* A call written as an option value takes `{}` as a body, which its reader judges. */
        {"value call", "\\x(fill: \\tint(a, amount: 40%))", false, LITRYN_SYNTAX_CONTENT, 0},
        {"value call body", "\\x(fill: \\tint(a){})", false, LITRYN_SYNTAX_CONTENT, 1},
        {"listed value call", "\\x(v: [\\folio, \\tint(a)])", false, LITRYN_SYNTAX_CONTENT, 0},
        {"group body", "\\x(mask: \\group{})", false, LITRYN_SYNTAX_CONTENT, 1},
        {"boolean body", "\\x(o: \\intersect{})", false, LITRYN_SYNTAX_CONTENT, 1},
        {"value Lua", "\\x(o: \\lua{})", false, LITRYN_SYNTAX_LUA_BODY, 1},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        CHECK(parse_bytes(cases[i].text, strlen(cases[i].text), &cases[i]));
    return true;
}

static bool lists_and_records(void)
{
    /* FRONTEND: [a, b] is a list, () the empty record, (1 + 2) grouping; a
     * parenthesised value list is invalid; [[ at a value start is a literal group. */
    const corpus_case cases[] = {
        {"list", "\\x(v: [a, b])", false, LITRYN_SYNTAX_SEQUENCE, 1},
        {"one element", "\\x(v: [a])", false, LITRYN_SYNTAX_SEQUENCE, 1},
        {"empty list", "\\x(v: [])", false, LITRYN_SYNTAX_SEQUENCE, 1},
        {"trailing comma", "\\x(v: [a, b,])", false, LITRYN_SYNTAX_SEQUENCE, 1},
        {"nested with a space", "\\x(v: [ [1, 2], [3] ])", false, LITRYN_SYNTAX_SEQUENCE, 3},
        {"empty record", "\\x(v: ())", false, LITRYN_SYNTAX_RECORD, 1},
        {"record", "\\x(v: (a: 1, b: 2))", false, LITRYN_SYNTAX_RECORD, 1},
        {"grouping", "\\x(v: (1 + 2) * 3)", false, LITRYN_SYNTAX_GROUP, 1},
        {"paren list is invalid", "\\x(v: (a, b))", true, LITRYN_SYNTAX_SEQUENCE, 1},
        {"paren single is invalid", "\\x(v: (a))", true, LITRYN_SYNTAX_SEQUENCE, 1},
        {"old empty record is invalid", "\\x(v: (:))", true, LITRYN_SYNTAX_RECORD, 0},
        {"double bracket is literal", "\\x(v: [[a, b]])", false, LITRYN_SYNTAX_LITERAL, 1},
        {"bindings do not belong in lists", "\\x(v: [a: 1])", true, LITRYN_SYNTAX_SEQUENCE, 1},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        CHECK(parse_bytes(cases[i].text, strlen(cases[i].text), &cases[i]));
    return true;
}

static bool calls_as_values(void)
{
    /* FRONTEND: a command call may stand where a value goes. */
    const corpus_case cases[] = {
        {"gradient", "\\rectangle(fill: \\linear-gradient([a, b], angle: 90deg))", false,
         LITRYN_SYNTAX_CONSTRUCT, 2},
        {"selector", "\\x(for: \\heading(level: 2), font-size: 14pt)", false,
         LITRYN_SYNTAX_CONSTRUCT, 2},
        {"in a list", "\\page(decorations: [\\tag(x: 1mm){M}, folio])", false,
         LITRYN_SYNTAX_CONSTRUCT, 2},
        {"lua still", "\\x(v: \\lua{return 1})", false, LITRYN_SYNTAX_LUA, 1},
        {"call in arithmetic", "\\x(v: \\gutter(2) + 1mm)", false, LITRYN_SYNTAX_BINARY, 1},
        {"calls on both sides", "\\x(v: \\gutter(2) + \\gutter(3) * 2)", false,
         LITRYN_SYNTAX_BINARY, 2},
        {"a lone call is no arithmetic", "\\x(v: \\gutter(2))", false, LITRYN_SYNTAX_BINARY, 0},
        {"grouped call", "\\x(v: (\\gutter(2) + 1mm) / 2)", false, LITRYN_SYNTAX_BINARY, 2},
        {"missing right operand", "\\x(v: \\gutter(2) +)", true, LITRYN_SYNTAX_BINARY, 1},
        {"escape is not a call", "\\x(v: \\-)", true, LITRYN_SYNTAX_CONSTRUCT, 1},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        CHECK(parse_bytes(cases[i].text, strlen(cases[i].text), &cases[i]));
    return true;
}

typedef struct literal_case
{
    const char *id;
    const char *text;
    bool error;
    size_t groups;
    const char *payload; /* The first one's lines; NULL where it has none. */
} literal_case;

static bool literal_payload(const literal_case *expect)
{
    const size_t length = strlen(expect->text);
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *tree = NULL;
    const litryn_allocator allocator = litryn_allocator_system();
    CHECK(litryn_source_create(allocator, expect->text, length, &source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(allocator, &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &tree) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(tree, source, tokens, 1) == LITRYN_OK);
    CHECK(test_syntax_check(tree, source, tokens, expect->text, length));
    bool ok = (litryn_syntax_tree_diagnostic_count(tree) != 0) == expect->error &&
              count_kind(tree, LITRYN_SYNTAX_LITERAL) == expect->groups;
    for (size_t i = 0; i < litryn_syntax_tree_node_count(tree) && ok; ++i)
    {
        litryn_syntax_node_info info;
        CHECK(litryn_syntax_tree_node(tree, i, &info) == LITRYN_OK);
        if (info.kind == LITRYN_SYNTAX_LITERAL)
        {
            const char *left = expect->payload;
            size_t child;
            CHECK(litryn_syntax_tree_first_child(tree, i, &child) == LITRYN_OK);
            while (child != LITRYN_SYNTAX_NONE)
            {
                litryn_syntax_node_info part;
                CHECK(litryn_syntax_tree_node(tree, child, &part) == LITRYN_OK);
                if (part.kind == LITRYN_SYNTAX_LITERAL_PAYLOAD)
                {
                    /* One line, with its line ending. */
                    const size_t line = left == NULL ? 0 : strcspn(left, "\r\n");
                    const size_t ending = left == NULL || left[line] == '\0'     ? 0
                                          : strncmp(left + line, "\r\n", 2) == 0 ? 2
                                                                                 : 1;
                    ok = ok && left != NULL && part.length == line + ending &&
                         memcmp(expect->text + part.start, left, part.length) == 0;
                    left += ok ? part.length : 0;
                }
                CHECK(litryn_syntax_tree_next_sibling(tree, child, &child) == LITRYN_OK);
            }
            ok = ok && (left == NULL || (left != expect->payload && *left == '\0'));
            break;
        }
    }
    if (!ok)
    {
        fprintf(stderr, "Literal %s: diagnostics=%zu groups=%zu\n", expect->id,
                litryn_syntax_tree_diagnostic_count(tree), count_kind(tree, LITRYN_SYNTAX_LITERAL));
    }
    litryn_syntax_tree_destroy(tree);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return ok;
}

static bool literal_groups(void)
{
    /* [ + N = + [ opens an opaque literal group wherever braced Content may
     * attach or a value may start (FRONTEND). Bare [[ in prose is prose. */
    const literal_case cases[] = {
        {"construct input", "\\x[[a \\b {c} -- d]]", false, 1, "a \\b {c} -- d"},
        {"verb braced body", "\\verb{a \\b {c} -- d}", false, 1, "a \\b {c} -- d"},
        {"verbatim lines", "\\verbatim{\nif x {\n  y\n}\n}", false, 1, "if x {\n  y\n}"},
        {"equation body", "\\equation{\\frac{a}{b}}", false, 1, "\\frac{a}{b}"},
        {"verb empty", "\\verb{}", false, 1, NULL},
        {"verb unterminated", "\\verb{a {b}", true, 1, "a {b}"},
        {"other commands parse braces", "\\x{a}", false, 0, NULL},
        {"after options", "\\x(n: 1)[[a]]", false, 1, "a"},
        {"space ends command", "\\x [[a]]", false, 0, NULL},
        {"space after options ends command", "\\x(n: 1) [[a]]", false, 0, NULL},
        {"line ending ends command", "\\x\n[[a]]", false, 0, NULL},
        {"comment ends command", "\\x\n-- note\n[[a]]", false, 0, NULL},
        {"blank line ends command", "\\x\n\n[[a]]", false, 0, NULL},
        {"compact command missing input", "\\strong [[a]]", true, 0, NULL},
        {"bare prose", "Use [[a]] here.", false, 0, NULL},
        {"empty", "\\x[[]]", false, 1, NULL},
        {"higher level", "\\x[==[a ]] ]=] b]==]", false, 1, "a ]] ]=] b"},
        {"mismatched level closer is data", "\\x[=[a]]", true, 1, "a]]"},
        {"opener line ending", "\\x[[\nline\n]]", false, 1, "line"},
        {"opener CRLF", "\\x[[\r\nline\r\n]]", false, 1, "line"},
        {"interior blank line", "\\x[[\na\n\nb\n]]", false, 1, "a\n\nb"},
        {"inline keeps final newline", "\\x[[a\n]]", false, 1, "a\n"},
        {"line-start comment is data", "\\x[[\n-- not a comment\n]]", false, 1, "-- not a comment"},
        {"long comment spans closer", "\\x[[--[[a]] b", false, 1, "--[[a"},
        {"string spans closer", "\\x[[\"a]]\"", false, 1, "\"a"},
        {"brace closer is data", "\\x{\\y[[}]]}", false, 1, "}"},
        {"unterminated owns EOF", "\\x[[a\n\nb", true, 1, "a\n\nb"},
        {"Lua body stays braced", "\\lua[[a]]", true, 0, NULL},
        {"one body; later groups are not its", "\\x[[a]]{b}[=[c]=]", false, 1, "a"},
        {"formatting", "\\strong[[a]]", false, 1, "a"},
        {"formatting after options", "\\emph()[[a]]", false, 1, "a"},
        {"formatting then a sibling group", "\\strong[[a]]{b}", false, 1, "a"},
        {"value", "\\x(text: [[a \"b\" \\n]])", false, 1, "a \"b\" \\n"},
        {"positional value", "\\x([=[a]=], 1)", false, 1, "a"},
        {"value unterminated", "\\x(text: [[a)", true, 1, "a)"},
        {"single bracket value is a list", "\\x(text: [a])", false, 0, NULL},
        {"style input", "\\format(font-size: 14pt)[[x]]", false, 1, "x"},
        {"heading input", "\\heading(level: 1)[[C -- D]]", false, 1, "C -- D"},
        /* A \\verbatim's closer takes the line it stands on. */
        {"listing, its closer indented", "\\verbatim{\n  a\n\t }", false, 1, "  a"},
        {"listing group, its closer indented", "\\verbatim[=[\na\n  ]=]", false, 1, "a"},
        {"listing CRLF, its closer indented", "\\verbatim{\r\na\r\n  }", false, 1, "a"},
        {"listing on its opener's line", "\\verbatim(style: s){a\n}", false, 1, "a"},
        {"listing, a blank line last", "\\verbatim{\na\n  \n  }", false, 1, "a\n  "},
        {"listing, text before its closer", "\\verbatim{\na\n  b }", false, 1, "a\n  b "},
        {"listing of its closer's line", "\\verbatim{\n  }", false, 1, NULL},
        {"listing of spaces", "\\verbatim{  }", false, 1, "  "},
        {"listing unterminated", "\\verbatim{\na\n  ", true, 1, "a\n  "},
        {"verb, its closer indented", "\\verb{\na\n  }", false, 1, "a\n  "},
        {"input, its closer indented", "\\x[[\na\n  ]]", false, 1, "a\n  "},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        CHECK(literal_payload(&cases[i]));
    }
    return true;
}

/* A command takes at most one body; a later group is a sibling in the surrounding text, so the
 * call's extent ends after its first group (LANGUAGE §12). Text in braces is no value:
 * CONTENT_VALUE is located at the group, which stays in the tree for recovery. */
static bool one_body_and_content_values(void)
{
    static const struct
    {
        const char *text;
        size_t extent;        /* Of the first command call node. */
        size_t start, length; /* The CONTENT_VALUE diagnostic, or length 0 for none. */
        size_t diagnostics;
    } cases[] = {
        {"\\pair{A}{B}", 8, 0, 0, 0},
        {"\\pair[[A]]{B}", 10, 0, 0, 0},
        {"\\pair(n: 1){A}{B}{C}", 14, 0, 0, 0},
        {"\\pair(label: {Caption}){A}", 26, 13, 9, 1},
        {"\\x(right: {B})", 14, 10, 3, 1},
        {"\\x({A})", 7, 3, 3, 1},
        {"\\document(title: {T})", 21, 17, 3, 1},
        /* A page's header and footer alone take text, at the option or at a key of its record. */
        {"\\document(footer: {T})", 22, 0, 0, 0},
        {"\\paginate(header: {T}){A}", 25, 0, 0, 0},
        {"\\page(p, footer: {T}){}", 23, 0, 0, 0},
        {"\\document(header: (first: none, rest: {T}))", 43, 0, 0, 0},
        {"\\document(header: {\\x(v: 1){T}})", 32, 0, 0, 0},
        {"\\x(header: {T})", 15, 11, 3, 1},
        {"\\document(header: [{T}])", 24, 19, 3, 1},
        {"\\document(header: (first: (rest: {T})))", 39, 33, 3, 1},
        {"\\document(header: {\\x(footer: {T})})", 36, 30, 3, 1},
        {"\\document(header: \\x(footer: {T}))", 34, 29, 3, 1},
        {"\\x(v: \"{a}\")", 12, 0, 0, 0},
        {"\\x(v: [[{a}]])", 14, 0, 0, 0},
        {"\\x(v: \\group{a})", 16, 0, 0, 0},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        litryn_source *source = NULL;
        litryn_token_stream *tokens = NULL;
        litryn_syntax_tree *tree = NULL;
        const litryn_allocator a = litryn_allocator_system();
        const size_t length = strlen(cases[i].text);
        CHECK(litryn_source_create(a, cases[i].text, length, &source) == LITRYN_OK);
        CHECK(litryn_token_stream_create(a, &tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(a, &tree) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(tree, source, tokens, 1) == LITRYN_OK);
        CHECK(test_syntax_check(tree, source, tokens, cases[i].text, length));
        const size_t call = kind_node(tree, LITRYN_SYNTAX_CONSTRUCT, 0);
        CHECK(call != LITRYN_SYNTAX_NONE);
        CHECK(test_syntax_record(tree, call).info.start == 0 &&
              test_syntax_record(tree, call).info.length == cases[i].extent);
        CHECK(litryn_syntax_tree_diagnostic_count(tree) == cases[i].diagnostics);
        size_t found = 0;
        for (size_t d = 0; d < litryn_syntax_tree_diagnostic_count(tree); ++d)
        {
            litryn_syntax_diagnostic diagnostic;
            CHECK(litryn_syntax_tree_diagnostic(tree, d, &diagnostic) == LITRYN_OK);
            if (diagnostic.code == LITRYN_SYNTAX_DIAG_CONTENT_VALUE)
            {
                CHECK(diagnostic.start == cases[i].start && diagnostic.length == cases[i].length);
                ++found;
            }
        }
        CHECK(found == (cases[i].length ? 1u : 0u));
        litryn_syntax_tree_destroy(tree);
        litryn_token_stream_destroy(tokens);
        litryn_source_destroy(source);
    }
    return true;
}

/* In text, a `{` that opens no command body, prose script, maths or literal body is BARE_GROUP
 * (LANGUAGE §2), located at the whole group, which stays parsed for recovery, after a command's
 * one body as anywhere else. Braces a command, a script, maths, a literal body or an option value
 * reads are not; `\{` and `\}` write braces. Code (the root and visual bodies) admits no text and
 * its readers locate a group there, so the parser does not. */
static bool bare_groups(void)
{
    static const struct
    {
        const char *text;
        size_t bare;          /* BARE_GROUP diagnostics. */
        size_t start, length; /* The first of them. */
        size_t diagnostics;   /* All of them. */
    } cases[] = {
        {"\\x{a {b} c}", 1, 5, 3, 1},
        {"\\x{{b}}", 1, 3, 3, 1},
        {"\\x{a{b}}", 1, 4, 3, 1},
        {"\\x{a\n{b}\nc}", 1, 5, 3, 1},
        {"\\x{\\y{A}{B}}", 1, 8, 3, 1},
        {"\\x{\\y{A} {B}}", 1, 9, 3, 1},
        {"\\x{\\strong{A}{B}}", 1, 13, 3, 1},
        {"\\x{\\strong {x}}", 0, 0, 0, 0},
        {"\\x{\\strong\n\n{x}}", 1, 12, 3, 3},
        {"\\x{^{a}{b}}", 1, 7, 3, 1},
        {"\\x{a {b {c} d} e}", 2, 5, 9, 2},
        {"\\x{a {b", 1, 5, 2, 3}, /* And a missing `}` for each group. */
        {"\\page(p){\\frame(f){ {x} }}", 1, 20, 3, 1},
        {"{b}", 0, 0, 0, 0},
        {"a {b} c", 0, 0, 0, 0},
        {"\\x{A}{B}", 0, 0, 0, 0},
        {"\\page(p){ {x} }", 0, 0, 0, 0},
        {"\\x{\\list{ {x} }}", 0, 0, 0, 0},
        {"\\x{a \\{b\\} c}", 0, 0, 0, 0},
        {"\\x{}", 0, 0, 0, 0},
        {"\\x{^{a} _{b}}", 0, 0, 0, 0},
        {"\\x{\\ref(x){}}", 0, 0, 0, 1},
        {"\\x{\\ref(x){y}}", 0, 0, 0, 1},
        {"\\x(v: {a})", 0, 0, 0, 1},
        {"\\x[[{a}]]", 0, 0, 0, 0},
        {"\\x{\\verb{a {b} c}}", 0, 0, 0, 0},
        {"\\x{\\verbatim{\n{b}\n}}", 0, 0, 0, 0},
        {"\\x{\\( a^{b}{c} \\)}", 0, 0, 0, 0},
        {"\\x{\\equation{\\frac{a}{b}}}", 0, 0, 0, 0},
        {"\\x{\\lua{return {1}}}", 0, 0, 0, 0},
        {"\\command(x){ return {1} }", 0, 0, 0, 0},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        litryn_source *source = NULL;
        litryn_token_stream *tokens = NULL;
        litryn_syntax_tree *tree = NULL;
        const litryn_allocator a = litryn_allocator_system();
        const size_t length = strlen(cases[i].text);
        CHECK(litryn_source_create(a, cases[i].text, length, &source) == LITRYN_OK);
        CHECK(litryn_token_stream_create(a, &tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(a, &tree) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(tree, source, tokens, 1) == LITRYN_OK);
        CHECK(test_syntax_check(tree, source, tokens, cases[i].text, length));
        size_t found = 0;
        bool located = true;
        for (size_t d = 0; d < litryn_syntax_tree_diagnostic_count(tree); ++d)
        {
            litryn_syntax_diagnostic diagnostic;
            CHECK(litryn_syntax_tree_diagnostic(tree, d, &diagnostic) == LITRYN_OK);
            if (diagnostic.code == LITRYN_SYNTAX_DIAG_BARE_GROUP && found++ == 0)
            {
                located =
                    diagnostic.start == cases[i].start && diagnostic.length == cases[i].length;
            }
        }
        if (!located || found != cases[i].bare ||
            litryn_syntax_tree_diagnostic_count(tree) != cases[i].diagnostics)
        {
            fprintf(stderr, "bare group %s: %zu of %zu, first located %d\n", cases[i].text, found,
                    litryn_syntax_tree_diagnostic_count(tree), located);
            return false;
        }
        litryn_syntax_tree_destroy(tree);
        litryn_token_stream_destroy(tokens);
        litryn_source_destroy(source);
    }
    return true;
}

/* `()` is an empty option list on any command (LANGUAGE §12 "Tokens"), with only blanks or a
 * comment inside too: no diagnostic. `{}` after a command that takes no body is CONTENT_COUNT,
 * located at the braces. */
static bool empty_options(void)
{
    static const struct
    {
        const char *text;
        litryn_syntax_diagnostic_code code;
        size_t start, length; /* The one diagnostic, or length 0 for none. */
    } cases[] = {
        {"\\x()", 0, 0, 0},
        {"\\x(\n)", 0, 0, 0},
        {"\\x(-- [c]\n)", 0, 0, 0},
        {"a\\page-number()b", 0, 0, 0},
        {"a\\page-number()(draft)", 0, 0, 0},
        {"\\x(a)", 0, 0, 0},
        {"\\x(a: ())", 0, 0, 0},
        {"a\\page-number{}b", LITRYN_SYNTAX_DIAG_CONTENT_COUNT, 13, 2},
        {"a\\space(){}b", LITRYN_SYNTAX_DIAG_CONTENT_COUNT, 9, 2},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        litryn_source *source = NULL;
        litryn_token_stream *tokens = NULL;
        litryn_syntax_tree *tree = NULL;
        const litryn_allocator a = litryn_allocator_system();
        CHECK(litryn_source_create(a, cases[i].text, strlen(cases[i].text), &source) == LITRYN_OK);
        CHECK(litryn_token_stream_create(a, &tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(a, &tree) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(tree, source, tokens, 1) == LITRYN_OK);
        size_t found = 0;
        for (size_t d = 0; d < litryn_syntax_tree_diagnostic_count(tree); ++d)
        {
            litryn_syntax_diagnostic diagnostic;
            CHECK(litryn_syntax_tree_diagnostic(tree, d, &diagnostic) == LITRYN_OK);
            if (diagnostic.code == cases[i].code)
            {
                CHECK(diagnostic.start == cases[i].start && diagnostic.length == cases[i].length);
                ++found;
            }
        }
        CHECK(found == litryn_syntax_tree_diagnostic_count(tree));
        CHECK(found == (cases[i].length ? 1u : 0u));
        litryn_syntax_tree_destroy(tree);
        litryn_token_stream_destroy(tokens);
        litryn_source_destroy(source);
    }
    return true;
}

bool test_parser(void)
{
    CHECK(empty_options());
    CHECK(one_body_and_content_values());
    CHECK(bare_groups());
    CHECK(parse_bytes(NULL, 0, NULL));
    CHECK(document_comments());
    CHECK(inline_maths());
    CHECK(prose_scripts());
    CHECK(table_cells());
    CHECK(name_end());
    CHECK(lists_and_records());
    CHECK(calls_as_values());
    CHECK(literal_groups());
    CHECK(comment_line_work());
    CHECK(corpus());
    CHECK(fragmentation());
    CHECK(peeks_across_spans());
    CHECK(text_ends_at_every_place());
    CHECK(cursor_and_slices());
    CHECK(expression_shapes());
    CHECK(formatting_shapes());
    CHECK(formatting_recovery());
    CHECK(content_flow_shapes());
    CHECK(inline_flow_continuation());
    CHECK(flow_allocation_failures());
    CHECK(builder_blocks());
    CHECK(escape_shapes());
    CHECK(random_inputs());
    CHECK(lifecycle_and_failure());
    CHECK(depth_and_prefixes());
    CHECK(nested_standalone());
    CHECK(inline_adversarial());
    return true;
}
