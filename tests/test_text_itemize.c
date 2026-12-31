#include "authored_reuse.h"
#include "edit_map.h"
#include "hash_slot.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "test.h"
#include "text_bytes.h"
#include "text_flow.h"
#include "utf8.h"

#include <stdint.h>
#include <string.h>

typedef struct fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
} fixture;

static const litryn_source_id source_id = {103};

static void destroy(fixture *f)
{
    litryn_authored_result_destroy(f->authored);
    litryn_syntax_tree_destroy(f->syntax);
    litryn_token_stream_destroy(f->tokens);
    litryn_source_destroy(f->source);
}

static bool create(fixture *f, const char *text, unsigned mode)
{
    *f = (fixture){0};
    CHECK(litryn_source_create(litryn_allocator_system(), text, strlen(text), &f->source) ==
          LITRYN_OK);
    if (mode == 2)
    {
        for (size_t i = 0; i < strlen(text); ++i)
        {
            litryn_source_edit edit = {
                .start = i, .delete_length = 1, .insert = "?", .insert_length = 1};
            CHECK(litryn_source_apply(f->source, litryn_source_revision(f->source), &edit, 1) ==
                  LITRYN_OK);
            edit.insert = text + i;
            CHECK(litryn_source_apply(f->source, litryn_source_revision(f->source), &edit, 1) ==
                  LITRYN_OK);
        }
    }
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &f->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &f->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f->tokens, f->source, litryn_source_revision(f->source)) ==
          LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f->syntax, f->source, f->tokens,
                                   litryn_source_revision(f->source)) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), f->source, f->syntax, source_id,
                                     &f->authored) == LITRYN_OK);
    if (mode == 1)
    {
        litryn_authored_result *reusable = NULL;
        CHECK(litryn_authored_reuse_initialize(f->authored, &reusable, NULL) == LITRYN_OK);
        bool equal = false;
        CHECK(litryn_authored_reuse_result_equal(f->authored, reusable, &equal) == LITRYN_OK &&
              equal);
        litryn_authored_result_destroy(f->authored);
        f->authored = reusable;
    }
    return true;
}

static litryn_typography_request request_for(fixture *f)
{
    return (litryn_typography_request){
        .source = f->source,
        .source_id = source_id,
        .authored = f->authored,
        .baseline = {.font_family = "Requested Serif",
                     .font_family_length = 15,
                     .font_size = {.absolute = {.numerator = 5, .denominator = 36},
                                   .em = {.denominator = 1}},
                     .language = "en-US",
                     .language_length = 5,
                     .origin_id = 42}};
}

static bool resolve(fixture *f, litryn_typography_result **out)
{
    litryn_typography_request request = request_for(f);
    litryn_typography_resolution resolution;
    CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &resolution) == LITRYN_OK);
    CHECK(resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
    *out = resolution.result;
    return true;
}

static bool itemize(fixture *f, const litryn_typography_result *typography,
                    litryn_text_itemize_report *out, litryn_text_itemization_view *view)
{
    CHECK(litryn_text_itemize(litryn_allocator_system(), f->source, source_id, typography, out) ==
          LITRYN_OK);
    CHECK(out->outcome == LITRYN_TEXT_ITEMIZED && out->result != NULL);
    CHECK(litryn_text_itemization_get(out->result, view) == LITRYN_OK);
    return true;
}

static bool logical(const litryn_text_itemization_view *v, const char *expected)
{
    const bool same =
        v->utf8_length == strlen(expected) && text_reads(v, 0, expected, v->utf8_length);
    char shown[256];
    if (!same)
    {
        fprintf(stderr, "logical wanted [%s], got [%s]\n", expected,
                text_copy(v, shown, sizeof(shown)));
    }
    CHECK(same);
    return true;
}

/* Every first logical position in a chunk's supplier index agrees with the flat records.
 * Check order independently, including suppliers that contribute only suppressed text. */
static bool supplier_starts(const litryn_text_chunk *chunk)
{
    CHECK(chunk->line_feed == (chunk->byte_count && memchr(chunk->bytes, '\n', chunk->byte_count)));
    if (!chunk->reaches)
    {
        return true;
    }
    bool ordered = true;
    size_t previous = 0;
    for (size_t i = 0; i < chunk->mapping_count; ++i)
    {
        const litryn_text_mapping_record m = litryn_text_chunk_mapping(chunk, i);
        if (m.logical_length)
        {
            ordered &= previous <= m.supplier && m.logical_start < UINT32_MAX;
            previous = m.supplier;
        }
    }
    CHECK(ordered == chunk->ordered_suppliers);
    for (size_t i = 0; ordered && i < chunk->supplier_count; ++i)
    {
        size_t first = UINT32_MAX;
        for (size_t j = 0; j < chunk->mapping_count; ++j)
        {
            const litryn_text_mapping_record m = litryn_text_chunk_mapping(chunk, j);
            if (m.supplier == i && m.logical_length)
            {
                first = m.logical_start;
                break;
            }
        }
        CHECK(first == chunk->reaches[i].first_logical);
    }
    return true;
}

/* Every authored fragment byte is covered once by actual mapping pieces. Group
 * output ranges can coincide; source ranges cannot bridge formatting syntax. */
static bool coverage(const litryn_text_itemization_view *v)
{
    size_t m = 0;
    for (size_t f = 0; f < litryn_typography_fragment_count(v->typography); ++f)
    {
        litryn_typography_fragment fragment;
        CHECK(litryn_typography_get_fragment(v->typography, f, &fragment) == LITRYN_OK);
        size_t covered = 0;
        while (m < v->mapping_count && litryn_text_mapping_get(v, m).context == fragment.context &&
               litryn_text_mapping_get(v, m).fragment_index == fragment.fragment_index)
        {
            const litryn_text_mapping map_value = litryn_text_mapping_get(v, m++);
            const litryn_text_mapping *map = &map_value;
            CHECK(litryn_authored_handle_equal(map->text, fragment.text));
            CHECK(map->origin.start == fragment.authored.origin.start + covered);
            CHECK(map->origin.role == fragment.authored.origin.role);
            CHECK(map->origin.source_entry == fragment.authored.origin.source_entry);
            CHECK(map->origin.length <= fragment.authored.origin.length - covered);
            covered += map->origin.length;
        }
        CHECK(covered == fragment.authored.origin.length);
    }
    CHECK(m == v->mapping_count);
    size_t position = 0;
    size_t map_index = 0;
    for (size_t i = 0; i < v->item_count; ++i)
    {
        const litryn_text_item item_value = litryn_text_item_get(v, i);
        const litryn_text_item *item = &item_value;
        CHECK(item->logical_start == position && item->first_mapping == map_index);
        CHECK(item->mapping_count != 0);
        CHECK(item->context == litryn_text_mapping_get(v, map_index).context);
        for (size_t j = 0; j < item->mapping_count; ++j)
        {
            const litryn_text_mapping map_value = litryn_text_mapping_get(v, map_index++);
            const litryn_text_mapping *map = &map_value;
            CHECK(map->logical_start == position && map->logical_length == item->logical_length);
            CHECK(map->role == item->kind);
        }
        position += item->logical_length;
    }
    CHECK(position == v->utf8_length && map_index == v->mapping_count);
    litryn_text_cursor chunks = {0};
    for (size_t i = 0; i < v->chunk_count; ++i)
    {
        CHECK(supplier_starts(litryn_text_place_at(&chunks, v->chunks, i)->chunk));
    }
    return true;
}

static bool same_view(const litryn_text_itemization_view *a, const litryn_text_itemization_view *b)
{
    CHECK(a->utf8_length == b->utf8_length && a->paragraph_count == b->paragraph_count &&
          a->item_count == b->item_count && a->mapping_count == b->mapping_count);
    CHECK(same_text(a, b));
    for (size_t i = 0; i < a->paragraph_count; ++i)
    {
        const litryn_text_paragraph x_at = litryn_text_paragraph_get(a, i);
        const litryn_text_paragraph *x = &x_at;
        const litryn_text_paragraph y_at = litryn_text_paragraph_get(b, i);
        const litryn_text_paragraph *y = &y_at;
        CHECK(litryn_authored_handle_equal(x->owner, y->owner) && x->context == y->context);
        CHECK(x->logical_start == y->logical_start && x->logical_length == y->logical_length);
        CHECK(x->first_item == y->first_item && x->item_count == y->item_count);
        CHECK(x->first_mapping == y->first_mapping && x->mapping_count == y->mapping_count);
    }
    for (size_t i = 0; i < a->item_count; ++i)
    {
        const litryn_text_item x_value = litryn_text_item_get(a, i);
        const litryn_text_item *x = &x_value;
        const litryn_text_item y_value = litryn_text_item_get(b, i);
        const litryn_text_item *y = &y_value;
        CHECK(x->kind == y->kind && x->suppression == y->suppression && x->context == y->context);
        CHECK(x->logical_start == y->logical_start && x->logical_length == y->logical_length);
        CHECK(x->first_mapping == y->first_mapping && x->mapping_count == y->mapping_count);
    }
    for (size_t i = 0; i < a->mapping_count; ++i)
    {
        const litryn_text_mapping x_value = litryn_text_mapping_get(a, i);
        const litryn_text_mapping *x = &x_value;
        const litryn_text_mapping y_value = litryn_text_mapping_get(b, i);
        const litryn_text_mapping *y = &y_value;
        CHECK(litryn_authored_handle_equal(x->text, y->text) && x->context == y->context);
        CHECK(x->fragment_index == y->fragment_index && x->role == y->role);
        CHECK(x->origin.start == y->origin.start && x->origin.length == y->origin.length);
        CHECK(x->origin.source_entry == y->origin.source_entry &&
              x->origin.occurrence == y->origin.occurrence && x->origin.role == y->origin.role);
        CHECK(x->logical_start == y->logical_start && x->logical_length == y->logical_length);
    }
    return true;
}

/* Each source byte's place in the text, and past the last one's, against every mapping read. */
static bool source_positions(const litryn_text_itemization_view *v)
{
    /* Each run of chunks standing in the document's order is halved. */
    size_t runs = 1;
    litryn_text_cursor chunk = {0};
    for (size_t c = 1; c < v->chunk_count; ++c)
    {
        const size_t last = litryn_text_place_at(&chunk, v->chunks, c - 1)->base.source;
        runs += litryn_text_place_at(&chunk, v->chunks, c)->base.source < last;
    }
    size_t halvings = runs;
    for (size_t n = v->chunk_count; n; n /= 2)
    {
        halvings += runs;
    }
    size_t end = 0;
    for (size_t i = 0; i < v->mapping_count; ++i)
    {
        const litryn_text_mapping m = litryn_text_mapping_get(v, i);
        const size_t last = m.origin.source_entry ? 0 : m.origin.start + m.origin.length;
        end = last > end ? last : end;
    }
    for (size_t at = 0; at <= end + 2; ++at)
    {
        size_t expected = 0;
        size_t latest = 0;
        bool starts = false;
        bool ends = false;
        bool holds = false;
        bool texts = false;
        for (size_t i = 0; i < v->mapping_count; ++i)
        {
            const litryn_text_mapping m = litryn_text_mapping_get(v, i);
            if (m.origin.source_entry || !m.origin.length)
            {
                continue;
            }
            ends = ends || m.origin.start + m.origin.length >= at;
            if (m.origin.start <= at)
            {
                const size_t into = at - m.origin.start;
                const size_t place =
                    m.logical_start + (into < m.logical_length ? into : m.logical_length);
                if (!starts || m.origin.start > latest ||
                    (m.origin.start == latest && place > expected))
                {
                    expected = place;
                    latest = m.origin.start;
                    holds = into == 0 || into == m.origin.length ||
                            (into < m.origin.length && m.origin.length == m.logical_length);
                    texts = m.logical_length != 0;
                }
                starts = true;
            }
        }
        size_t position = 0;
        size_t visited = 0;
        const bool found = litryn_text_source_position(v->chunks, at, &position, &visited);
        CHECK(found == (starts && ends) && (!found || position == expected) &&
              visited <= v->mapping_count + halvings);
        size_t read = 0;
        CHECK(litryn_text_source_position_read_all(v->chunks, at, &read) == found &&
              (!found || read == position));
        /* Before: the mapping starting last, whether or not one ends past `at`, and whether it
         * holds `at`. */
        visited = 0;
        bool held = false;
        CHECK(litryn_text_source_before(v->chunks, at, &read, &held, &visited) == starts &&
              (!starts || (read == expected && held == holds)) &&
              visited <= v->mapping_count + halvings);
        /* After: the mapping starting first at or after `at`. */
        bool later = false;
        size_t first = 0;
        size_t first_place = 0;
        for (size_t i = 0; i < v->mapping_count; ++i)
        {
            const litryn_text_mapping m = litryn_text_mapping_get(v, i);
            if (m.origin.source_entry || !m.origin.length || m.origin.start < at)
            {
                continue;
            }
            if (!later || m.origin.start < first ||
                (m.origin.start == first && m.logical_start < first_place))
            {
                later = true;
                first = m.origin.start;
                first_place = m.logical_start;
            }
        }
        /* Around: before's, one with no text holding just its start, and after's where none holds
         * `at`, from one halving. */
        holds = holds && (texts || latest == at);
        later = later && !(starts && holds);
        size_t near = 0;
        bool next = false;
        visited = 0;
        CHECK(litryn_text_source_around(v->chunks, at, &read, &held, &near, &next, &visited) ==
                  starts &&
              (!starts || (read == expected && held == holds)) && next == later &&
              (!later || near == first_place) && visited <= v->mapping_count + halvings);
    }
    return true;
}

/* The item search against a linear scan: every bound, every position from zero to past the text,
 * with no hint and with each item (and the count) as the hint, from every cursor (persistent empty
 * paragraphs' item-less chunks: test_content_realize). */
static bool searches(const litryn_text_itemization_view *v)
{
    CHECK(source_positions(v));
    const litryn_text_item_bound bounds[] = {LITRYN_TEXT_ITEM_ENDS_PAST,
                                             LITRYN_TEXT_ITEM_ENDS_AT_OR_PAST,
                                             LITRYN_TEXT_ITEM_STARTS_AT_OR_PAST};
    for (size_t b = 0; b < 3; ++b)
    {
        for (size_t x = 0; x <= v->utf8_length + 1; ++x)
        {
            size_t expected = v->item_count;
            for (size_t i = 0; i < v->item_count; ++i)
            {
                const litryn_text_item t = litryn_text_item_get(v, i);
                const size_t end = t.logical_start + t.logical_length;
                if (b == 0 ? end > x : b == 1 ? end >= x : t.logical_start >= x)
                {
                    expected = i;
                    break;
                }
            }
            for (size_t h = 0; h <= v->item_count + 1; ++h)
            {
                const size_t hint = h == v->item_count + 1 ? SIZE_MAX : h;
                for (size_t start = 0; start < v->chunk_count; ++start)
                {
                    litryn_text_cursor at = {0};
                    (void)litryn_text_cursor_seek(&at, v->chunks, start);
                    size_t probes = 0;
                    CHECK(litryn_text_item_search(v, &at, bounds[b], x, hint, &probes) == expected);
                }
            }
        }
    }
    return true;
}

static bool cases(void)
{
    const struct
    {
        const char *source, *text, *kinds;
        size_t paragraphs;
    } table[] = {{"abc", "abc", "T", 1},
                 /* Paragraph edges, whitespace and explicit spaces. */
                 {"Hello\\strong{   }", "Hello", "TS", 1},
                 {"\\emph{ \\strong{ Hello } }", "Hello", "STS", 1},
                 {"\xc2\xa0test\xc2\xa0", "\xc2\xa0test\xc2\xa0", "T", 1},
                 {"Hello\n\\space()\nworld", "Hello   world", "TOEOT", 1},
                 {"Hello\\space()\n    world", "Hello  world", "TEOT", 1},
                 {"Hello\n\xc2\xa0world", "Hello \xc2\xa0world", "TOT", 1},
                 {"a  \\!  b", "a ! b", "TOTOT", 1},
                 {"a \\space() b", "a   b", "TOEOT", 1},
                 {"a  \\space()  b", "a   b", "TOEOT", 1},
                 {"\\strong{\\emph{\\strong{a\t \tb}}}", "a b", "TOT", 1},
                 {"aa \\space()zz", "aa  zz", "TOET", 1},
                 {"aa X\\space()zz", "aa X zz", "TET", 1},
                 {"a\\space\n(word)", "a  (word)", "TEOT", 1},
                 {"aword\\space()b", "aword b", "TET", 1},
                 {"a\\space(\n-- [keep]\n thin)word", "a\xe2\x80\x89word", "TTT", 1},
                 {"some\n-- [note]\nthing", "some thing", "TOT", 1},
                 {"\\strong{some--[[note]]thing}", "some--[[note]]thing", "T", 1},
                 {"some\n -- [note]\n thing", "some thing", "TOT", 1},
                 {"\\strong{Run tool --help\nnow.}", "Run tool --help now.", "TOT", 1},
                 {"Hello\n  -- note\nworld.", "Hello world.", "TOT", 1},
                 {"Hello\n\n-- note\nworld.", "Helloworld.", "TT", 2},
                 {" -- note\n-- =[x]=\n", "", "", 0},
                 {"-- note\nHello\n -- tail\n", "Hello", "T", 1},

                 {"\\--[[note]]", "--[[note]]", "TT", 1},
                 {"\\strong{\\\\--note}", "\\--note", "TT", 1},
                 {"// prose /* literal */", "// prose /* literal */", "T", 1},
                 /* A single space between two words is text with them; every other is an item. */
                 {"a b", "a b", "T", 1},
                 {"a b  c d", "a b c d", "TOT", 1},
                 {"a b\tc d ", "a b c d", "TOTS", 1},
                 {" a b \\newline() c d", "a b\nc d", "STSHST", 1},
                 {"a \\*b c\\* d", "a *b c* d", "TOTTTOT", 1},
                 {"a b\xe2\x80\xa8 c d", "a b\nc d", "THST", 1},
                 {"a      b", "a b", "TOT", 1},
                 {"a\t \tb", "a b", "TOT", 1},
                 {"   abc", "abc", "ST", 1},
                 {"abc   ", "abc", "TS", 1},
                 {"   abc   ", "abc", "STS", 1},
                 {"Hello \\strong{ world}", "Hello world", "TOT", 1},
                 {"Hello\\strong{ world}", "Hello world", "TOT", 1},
                 {"Hello \\strong{world}", "Hello world", "TOT", 1},
                 {"Hello \\strong{ world } tail", "Hello world tail", "TOTOT", 1},
                 {"a\\space()b", "a b", "TET", 1},
                 {"a\\space", "a ", "TE", 1},
                 {"a \\space", "a  ", "TOE", 1},
                 {"a \\space()b", "a  b", "TOET", 1},
                 {"a \\space\\strong{b}", "a  b", "TOET", 1},
                 {"a \\space\\emph{b}", "a  b", "TOET", 1},
                 {"a \\space\\{b\\}", "a  {b}", "TOETTT", 1},
                 {"a\\newline().x", "a\n.x", "THT", 1},
                 {"a\\newline().xy", "a\n.xy", "THT", 1},
                 {"a\\newline.5", "a\n.5", "THT", 1},
                 {"a\\newline. x", "a\n. x", "THT", 1},
                 {"a\\space\\newline\\space()b", "a \n b", "TEHET", 1},
                 {"\\strong{ a }", "a", "STS", 1},
                 {"a\\strong{ \\emph{ \\format{b}}}", "a b", "TOT", 1},
                 {"a\\space()\\space()b", "a  b", "TEET", 1},
                 {"\\space()a", " a", "ET", 1},
                 {"a\\space()", "a ", "TE", 1},
                 {"a   \\newline()   b", "a\nb", "TSHST", 1},
                 {"a\\space()\\newline()\\space()b", "a \n b", "TEHET", 1},
                 {"a\\newline()\\newline()b", "a\n\nb", "THHT", 1},
                 {"a\n  b", "a b", "TOT", 1},
                 {"a\r\n  b", "a b", "TOT", 1},
                 {"a\r  b", "a b", "TOT", 1},
                 {"a\\strong{ \\emph{ \\format{b}}}", "a b", "TOT", 1},
                 {"a \\strong{\\newline() }b", "a\nb", "TSHST", 1},
                 {"\\strong{ a }", "a", "STS", 1},
                 {"\\*", "*", "T", 1},
                 {"é é λ 😀 👩‍💻", "é é λ 😀 👩‍💻", "T", 1},
                 {"אבג العربية 中文", "אבג العربية 中文", "T", 1},
                 {"a b", "a b", "T", 1},
                 {"e\\strong{́}", "é", "TT", 1},
                 {"f\\format{i}", "fi", "TT", 1},
                 {"a\\format{}b", "ab", "TT", 1},
                 {"a\\format{--b}", "a--b", "TT", 1},
                 {"Before.\n\n\\block{First.\n\nSecond.}\n\nAfter.", "Before.First.Second.After.",
                  "TTSTT", 4},
                 {"\\format[[a\n\nb]]", "a b", "TOT", 1},
                 {"\\strong[[a\r\n\r\nb]]", "a b", "TOT", 1},
                 {"a \\format{ b} c", "a b c", "TOTOT", 1},
                 {"a\\format{b } c", "ab c", "TTOT", 1},
                 {" \\format{ a } ", "a", "STS", 1},
                 {"a \\format{} b", "a b", "TOT", 1},
                 {"a\\format{ \\newline() } b", "a\nb", "TSHST", 1},
                 {"\\format(font-size: 12pt){ a }", "a", "STS", 1},
                 {"\\newline()", "\n", "H", 1},
                 {"\\newline", "\n", "H", 1},
                 {"A\\newline (Aside)", "A\n(Aside)", "THST", 1},
                 {"A\\newline()(Aside)", "A\n(Aside)", "THT", 1},
                 {"   \\newline()   ", "\n", "SHS", 1},
                 {"", "", "", 0},
                 {"abc\n\ndef", "abcdef", "TT", 2},
                 /* \\verbatim: the shared indentation unshown, the closer's line no text. */
                 {"\\verbatim{\n    a\n      b\n    }", "a\n  b", "STHSEET", 1},
                 {"\\verbatim{\n\tx\n\t\ty\n}", "x\n\ty", "STHST", 1},
                 {"\\verbatim{\n  a\n\tb\n}", "  a\n\tb", "EETHT", 1},
                 {"\\verbatim{\n    a\n\n  \n    b\n    }", "a\n\n\nb", "STHHSHST", 1},
                 {"\\verbatim{\r\n  a\r\n  b\r\n  }", "a\nb", "STHST", 1},
                 {"\\verbatim[[\n  a\n\n]]", "a\n", "STH", 1},
                 {"\\verb{  a  b}", "  a  b", "EETEET", 1}};

    const char codes[] = "TOEHS";
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); ++i)
        {
            fixture f;
            CHECK(create(&f, table[i].source, mode));
            litryn_typography_result *typography;
            CHECK(resolve(&f, &typography));
            litryn_text_itemize_report before;
            litryn_text_itemization_view before_view;
            CHECK(itemize(&f, typography, &before, &before_view));
            for (size_t compact = 0; compact < 2; ++compact)
            {
                if (compact)
                {
                    CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) ==
                          LITRYN_OK);
                }
                litryn_text_itemize_report report;
                litryn_text_itemization_view v;
                CHECK(itemize(&f, typography, &report, &v));
                CHECK(same_view(&before_view, &v));
                CHECK(searches(&v));
                CHECK(logical(&v, table[i].text));
                CHECK(coverage(&v));
                if (v.item_count != strlen(table[i].kinds))
                {
                    fprintf(stderr, "case %zu [%s] items %zu\n", i, table[i].source, v.item_count);
                }
                CHECK(v.item_count == strlen(table[i].kinds));
                for (size_t j = 0; j < v.item_count; ++j)
                {
                    CHECK(codes[litryn_text_item_get(&v, j).kind] == table[i].kinds[j]);
                }
                CHECK(v.paragraph_count == table[i].paragraphs);
                litryn_text_itemization_destroy(report.result);
            }
            litryn_text_itemization_destroy(before.result);
            litryn_typography_destroy(typography);
            destroy(&f);
        }
    }
    return true;
}

/* A character that ends a line does as `\\newline` does, over its own bytes. */
static bool exact_maps(void)
{
    const struct
    {
        const char *source, *text;
        size_t starts[8], lengths[8], logical[8], emitted[8], count;
    } cases[] = {
        {"a b", "a b", {0}, {3}, {0}, {3}, 1},
        {"a b  c", "a b c", {0, 3, 5}, {3, 2, 1}, {0, 3, 4}, {3, 1, 1}, 3},
        {"a      b", "a b", {0, 1, 7}, {1, 6, 1}, {0, 1, 2}, {1, 1, 1}, 3},
        {"   abc   ", "abc", {0, 3, 6}, {3, 3, 3}, {0, 0, 3}, {0, 3, 0}, 3},
        {"a   \\newline()   b",
         "a\nb",
         {0, 1, 4, 14, 17},
         {1, 3, 10, 3, 1},
         {0, 1, 1, 2, 2},
         {1, 0, 1, 0, 1},
         5},
        {"a\r\n  b", "a b", {0, 1, 3, 5}, {1, 2, 2, 1}, {0, 1, 1, 2}, {1, 1, 1, 1}, 4},
        {"\\*é", "*é", {0, 2}, {2, 2}, {0, 1}, {1, 2}, 2},
        {"a \\format{ b} c",
         "a b c",
         {0, 1, 10, 11, 13, 14},
         {1, 1, 1, 1, 1, 1},
         {0, 1, 1, 2, 3, 4},
         {1, 1, 1, 1, 1, 1},
         6},
        {"a\xe2\x80\xa8 b", "a\nb", {0, 1, 4, 5}, {1, 3, 1, 1}, {0, 1, 2, 2}, {1, 1, 0, 1}, 4},
        {"\xe2\x80\xa9\xc2\x85", "\n\n", {0, 3}, {3, 2}, {0, 1}, {1, 1}, 2}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        fixture f;
        CHECK(create(&f, cases[i].source, 0));
        litryn_typography_result *typography;
        CHECK(resolve(&f, &typography));
        litryn_text_itemize_report report;
        litryn_text_itemization_view v;
        CHECK(itemize(&f, typography, &report, &v));
        CHECK(logical(&v, cases[i].text));
        if (v.mapping_count != cases[i].count)
        {
            fprintf(stderr, "map case %zu count %zu\n", i, v.mapping_count);
        }
        CHECK(v.mapping_count == cases[i].count);
        for (size_t j = 0; j < v.mapping_count; ++j)
        {
            CHECK(litryn_text_mapping_get(&v, j).origin.start == cases[i].starts[j]);
            CHECK(litryn_text_mapping_get(&v, j).origin.length == cases[i].lengths[j]);
            CHECK(litryn_text_mapping_get(&v, j).logical_start == cases[i].logical[j]);
            CHECK(litryn_text_mapping_get(&v, j).logical_length == cases[i].emitted[j]);
        }
        if (i == 3)
        {
            CHECK(litryn_text_item_get(&v, 0).suppression ==
                  LITRYN_TEXT_SUPPRESSION_PARAGRAPH_START);
            CHECK(litryn_text_item_get(&v, 2).suppression == LITRYN_TEXT_SUPPRESSION_PARAGRAPH_END);
        }
        if (i == 4)
        {
            CHECK(litryn_text_item_get(&v, 1).suppression == LITRYN_TEXT_SUPPRESSION_HARD_BREAK);
            CHECK(litryn_text_item_get(&v, 3).suppression == LITRYN_TEXT_SUPPRESSION_HARD_BREAK);
        }
        litryn_text_itemization_destroy(report.result);
        litryn_typography_destroy(typography);
        destroy(&f);
    }
    return true;
}

/* Words and the single spaces between them are one item and one mapping, however long the text and
 * wherever pieces of the source meet. */
static bool words_in_one_item(void)
{
    static const char word[] = "word ";
    char text[4096];
    size_t used = 0;
    for (; used + sizeof(word) <= sizeof(text); used += sizeof(word) - 1)
    {
        memcpy(text + used, word, sizeof(word));
    }
    text[used - 1] = 0;
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        fixture f;
        litryn_typography_result *typography = NULL;
        litryn_text_itemize_report report;
        litryn_text_itemization_view v;
        CHECK(create(&f, text, mode) && resolve(&f, &typography) &&
              itemize(&f, typography, &report, &v) && logical(&v, text) && coverage(&v));
        CHECK(v.item_count == 1 && v.mapping_count == 1 && report.work.items == 1);
        litryn_text_itemization_destroy(report.result);
        litryn_typography_destroy(typography);
        destroy(&f);
    }
    return true;
}

/* The lengths told of a text's characters, eight bytes at a time where they are letters of one byte
 * or two, are those of a walk from one to the next: with any two bytes at any place among such
 * letters. */
static bool characters_are_told(void)
{
    static const unsigned char letters[] = "a \xd7\x90"
                                           "bc\xc3\xbf"
                                           "\xd7\xaa"
                                           "d\xce\x80"
                                           " \xdf\xbf"
                                           "ef~\xd0\x80";
    size_t whole = 0;
    for (size_t at = 0; at < sizeof(letters) - 1; ++at)
    {
        for (unsigned pair = 0; pair < 0x10000u; ++pair)
        {
            unsigned char bytes[sizeof(letters) + 1];
            const size_t length = sizeof(bytes);
            memcpy(bytes, letters, at);
            bytes[at] = (unsigned char)(pair >> 8);
            bytes[at + 1] = (unsigned char)pair;
            memcpy(bytes + at + 2, letters + at, sizeof(letters) - 1 - at);
            size_t walked[3] = {0};
            for (size_t kind = 0; kind < 3; ++kind)
            {
                for (size_t character = 1; character && walked[kind] < length;)
                {
                    const unsigned char *next = bytes + walked[kind];
                    const size_t left = length - walked[kind];
                    character =
                        kind ? litryn_utf8_text_at(next, left) : litryn_utf8_scalar_at(next, left);
                    character = kind == 2 && litryn_utf8_line_end_at(next, left) ? 0 : character;
                    walked[kind] += character;
                }
            }
            CHECK(litryn_utf8_well_formed_length(bytes, length) == walked[0] &&
                  litryn_utf8_text_length(bytes, length) == walked[1] &&
                  litryn_utf8_set_length(bytes, length) == walked[2]);
            whole += walked[0] == length;
        }
    }
    CHECK(whole);
    return true;
}

/* What is no part of a word stands apart from the text around it at every place among `letters`,
 * each of `width` bytes, in one piece of the source as in pieces of a byte. */
static bool apart_among(const char *letters, size_t width)
{
    static const struct
    {
        const char *bytes, *shown;
        bool whole; /* It is part of a word, or a space between two. */
    } cases[] = {{"  ", " ", false},
                 {"\t", " ", false},
                 {" \t ", " ", false},
                 {"\x01", "\xef\xbf\xbd", false},
                 {"\x7f", "\xef\xbf\xbd", false},
                 {"\xc2\x85", "\n", false},
                 {"\xe2\x80\xa8", "\n", false},
                 {" ", " ", true},
                 {"\xc3\xa9", "\xc3\xa9", true},
                 {"\xe2\x80\x94", "\xe2\x80\x94", true}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        const size_t length = strlen(cases[i].bytes);
        const size_t shown = strlen(cases[i].shown);
        for (size_t at = width; at <= 18; at += width)
        {
            char text[40];
            char expected[40];
            CHECK(snprintf(text, sizeof(text), "%.*s%s%s", (int)at, letters, cases[i].bytes,
                           letters + at) > 0);
            CHECK(snprintf(expected, sizeof(expected), "%.*s%s%s", (int)at, letters, cases[i].shown,
                           letters + at) > 0);
            for (unsigned mode = 0; mode < 3; mode += 2)
            {
                fixture f;
                litryn_typography_result *typography = NULL;
                litryn_text_itemize_report report;
                litryn_text_itemization_view v;
                CHECK(create(&f, text, mode) && resolve(&f, &typography) &&
                      itemize(&f, typography, &report, &v) && logical(&v, expected));
                CHECK(v.mapping_count == (cases[i].whole ? 1u : 3u));
                if (!cases[i].whole)
                {
                    const litryn_text_mapping before = litryn_text_mapping_get(&v, 0);
                    const litryn_text_mapping set = litryn_text_mapping_get(&v, 1);
                    const litryn_text_mapping after = litryn_text_mapping_get(&v, 2);
                    CHECK(before.origin.start == 0 && before.origin.length == at);
                    CHECK(set.origin.start == at && set.origin.length == length &&
                          set.logical_start == at && set.logical_length == shown);
                    CHECK(after.origin.start == at + length &&
                          after.origin.length == strlen(letters) - at);
                }
                litryn_text_itemization_destroy(report.result);
                litryn_typography_destroy(typography);
                destroy(&f);
            }
        }
    }
    return true;
}

static bool apart_at_every_place(void)
{
    return apart_among("abcdefghijklmnopqrstuvwxyz", 1) &&
           apart_among("\xd7\x90\xd7\x91\xd7\x92\xd7\x93\xd7\x94\xd7\x95\xd7\x96\xd7\x97\xd7\x98"
                       "\xd7\x99\xd7\x9a\xd7\x9b\xd7\x9c",
                       2);
}

/* SourceId binding is caller-owned, not a retained source-object pointer. This
 * deliberately violated binding exercises the itemizer's independent decoder;
 * it is not permission to rebind a live semantic snapshot to different bytes. Each maximal run that
 * is no text, bytes no UTF-8 holds and control characters alike, stands as one U+FFFD (LANGUAGE
 * "Problems and their stand-ins"), a mapping of its own of role MALFORMED over the whole run; the
 * text around it is mapped byte for byte. */
static bool runs_of_no_text(void)
{
    fixture f;
    CHECK(create(&f, "abcd", 0));
    litryn_typography_result *typography;
    CHECK(resolve(&f, &typography));

    static const struct
    {
        unsigned char bytes[4];
        const char *text;
        size_t runs[2][2]; /* Start and length of each run; a zero length ends them. */
    } cases[] = {
        {{0xc0, 0xaf, 'x', 'x'}, "\xef\xbf\xbdxx", {{0, 2}}},
        {{0xed, 0xa0, 0x80, 'x'}, "\xef\xbf\xbdx", {{0, 3}}},
        {{0xf4, 0x90, 0x80, 0x80}, "\xef\xbf\xbd", {{0, 4}}},
        {{'x', 'x', 'x', 0xc2}, "xxx\xef\xbf\xbd", {{3, 1}}},
        {{0x80, 'x', 'x', 'x'}, "\xef\xbf\xbdxxx", {{0, 1}}},
        {{0xe9, 'x', 0xe9, 0xe9}, "\xef\xbf\xbdx\xef\xbf\xbd", {{0, 1}, {2, 2}}},
        {{0xc3, 0xa9, 0xe2, 0x82}, "\xc3\xa9\xef\xbf\xbd", {{2, 2}}},
        {{'x', 0x01, 'x', 0x7f}, "x\xef\xbf\xbdx\xef\xbf\xbd", {{1, 1}, {3, 1}}},
        {{'x', 0x0b, 0x0c, 'x'}, "x\xef\xbf\xbdx", {{1, 2}}},
        {{0x00, 0xff, 0xc2, 0x80}, "\xef\xbf\xbd", {{0, 4}}},
        {{0xc2, 0x9f, 0xc3, 0xa9}, "\xef\xbf\xbd\xc3\xa9", {{0, 2}}},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        litryn_source *invalid;
        CHECK(litryn_source_create(litryn_allocator_system(), cases[i].bytes, 4, &invalid) ==
              LITRYN_OK);
        test_allocator_state state = {0};
        litryn_text_itemize_report report;
        CHECK(litryn_text_itemize(test_allocator_make(&state), invalid, source_id, typography,
                                  &report) == LITRYN_OK);
        CHECK(report.outcome == LITRYN_TEXT_ITEMIZED && report.result != NULL);
        litryn_text_itemization_view v;
        CHECK(litryn_text_itemization_get(report.result, &v) == LITRYN_OK);
        CHECK(v.utf8_length == strlen(cases[i].text) &&
              text_reads(&v, 0, cases[i].text, v.utf8_length));
        CHECK(v.paragraph_count == 1 &&
              litryn_text_sequence_find_paragraph(v.chunks, 0, LITRYN_TEXT_PART_MALFORMED) == 0);
        size_t runs = 0, mapped = 0;
        for (size_t m = 0; m < v.mapping_count; ++m)
        {
            const litryn_text_mapping map = litryn_text_mapping_get(&v, m);
            CHECK(map.origin.start == mapped);
            mapped += map.origin.length;
            if (map.role != LITRYN_TEXT_ITEM_MALFORMED)
            {
                CHECK(map.role == LITRYN_TEXT_ITEM_TEXT &&
                      map.logical_length == map.origin.length &&
                      !memcmp(text_at(&v, map.logical_start), cases[i].bytes + map.origin.start,
                              map.origin.length));
                continue;
            }
            CHECK(runs < 2 && map.origin.start == cases[i].runs[runs][0] &&
                  map.origin.length == cases[i].runs[runs][1] && map.logical_length == 3 &&
                  !memcmp(text_at(&v, map.logical_start), "\xef\xbf\xbd", 3));
            ++runs;
        }
        CHECK(mapped == 4 && (runs == 2 || !cases[i].runs[runs][1]));
        /* The run the edit planners step over is the same one. */
        for (size_t r = 0; r < runs; ++r)
        {
            const size_t at = cases[i].runs[r][0];
            CHECK(litryn_utf8_no_text_at(cases[i].bytes + at, 4 - at) == cases[i].runs[r][1]);
        }
        litryn_text_itemization_destroy(report.result);
        CHECK(state.live_count == 0 && !state.metadata_error);
        litryn_source_destroy(invalid);
    }
    litryn_typography_destroy(typography);
    destroy(&f);
    return true;
}

static bool presentation_flow(void)
{
    const char *names[] = {"strong", "emph", "format(font-weight: 700)"};

    const struct
    {
        const char *pattern, *text;
        size_t paragraphs, first_length;
    } cases[] = {
        {"Before\n\\%s{important words}\nafter.", "Before important words after.", 1, 29},
        {"\\%s{First paragraph.}\n\n\\%s{Second paragraph.}", "First paragraph.Second paragraph.",
         2, 16},
        {"Before \\%s{A.}\n\n\\%s{B.} after.", "Before A.B. after.", 2, 9},
        {"a \\%s{ b} c", "a b c", 1, 5},
        {"a\\%s{}b", "ab", 1, 2},
        {"a \\%s{} b", "a b", 1, 3},
        {"a\\%s{\n-- [note]\n}b", "a b", 1, 3},
        {"a\\%s{\n}b", "a b", 1, 3},
        {"a\\%s{}\n\n\\%s{}b", "ab", 2, 1},
        {"a\\%s{\n-- note\n}b", "a b", 1, 3},
        {"a\\%s{-- b}", "a-- b", 1, 5},
        {"a\\%s{ b}", "a b", 1, 3},
        {"\\%s{ a }", "a", 1, 1},
        {"\\%s{A}\\emph{B}", "AB", 1, 2},
        {"\\%s{A}\n\\emph{B}", "A B", 1, 3},
        {"\\%s{A}\n\n\\emph{B}", "AB", 2, 1},
        {"\\%s{One \\format(italic: true){two.}}\n\n\\%s{\\format(italic: true){Three.} Four.} "
         "Outside.",
         "One two.Three. Four. Outside.", 2, 8},
        {"a\\%s{}\n\n\\%s{b}\n\n\\%s{}c", "abc", 3, 1},
        {"\\%s{ }\n\n\\%s{ }", "", 0, 0},
        {"e\\%s{́}", "é", 1, 3},
        {"א\\%s{ב} c", "אב c", 1, 6},
        {"a\\%s{b\\newline()c}d", "ab\ncd", 1, 5},
        {"a \\%s{\\space() b} c", "a   b c", 1, 7},
    };

    for (size_t name = 0; name < sizeof(names) / sizeof(names[0]); ++name)
    {
        for (unsigned ending = 0; ending < 3; ++ending)
            for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c)
            {
                /* Each `%s` names the wrapper: a paragraph break closes it and opens it again
                 * (LANGUAGE §12: an inline body holds no blank line). */
                char pattern[256];
                char source[512];
                int length = 0;
                for (const char *at = cases[c].pattern, *hole; *at; at = hole + 2)
                {
                    hole = strstr(at, "%s");
                    CHECK(hole != NULL || length > 0);
                    if (!hole)
                    {
                        length +=
                            snprintf(pattern + length, sizeof(pattern) - (size_t)length, "%s", at);
                        break;
                    }
                    length += snprintf(pattern + length, sizeof(pattern) - (size_t)length, "%.*s%s",
                                       (int)(hole - at), at, names[name]);
                    CHECK((size_t)length < sizeof(pattern));
                }
                CHECK(length > 0 && (size_t)length < sizeof(pattern));
                size_t used = 0;
                for (size_t b = 0; b < (size_t)length; ++b)
                {
                    if (pattern[b] == '\n' && ending != 0)
                    {
                        source[used++] = '\r';
                        if (ending == 1)
                            source[used++] = '\n';
                    }
                    else
                        source[used++] = pattern[b];
                }
                source[used] = 0;
                fixture f;
                CHECK(create(&f, source, (unsigned)(c % 3)));
                litryn_typography_result *typography;
                CHECK(resolve(&f, &typography));
                litryn_text_itemize_report report;
                litryn_text_itemization_view v;
                CHECK(itemize(&f, typography, &report, &v));
                if (v.paragraph_count != cases[c].paragraphs || !logical(&v, cases[c].text))
                    fprintf(stderr, "presentation flow %s case %zu: paragraphs=%zu\n", names[name],
                            c, v.paragraph_count);
                CHECK(v.paragraph_count == cases[c].paragraphs && logical(&v, cases[c].text));
                CHECK(v.paragraph_count == 0 ||
                      litryn_text_paragraph_get(&v, 0).logical_length == cases[c].first_length);
                CHECK(coverage(&v));
                if (c == 2)
                {
                    for (size_t i = 0; i < v.item_count; ++i)
                    {
                        const litryn_text_item item_value = litryn_text_item_get(&v, i);
                        const litryn_text_item *item = &item_value;
                        if (item->kind != LITRYN_TEXT_ITEM_TEXT)
                            continue;
                        litryn_typography_context context;
                        CHECK(litryn_typography_get_context(typography, item->context, &context) ==
                              LITRYN_OK);
                        const bool inside = item->logical_start >= 7 && item->logical_start < 11;
                        CHECK((context.values->weight == LITRYN_TYPOGRAPHY_BOLD) ==
                              (inside && (name == 0 || name == 2)));
                        CHECK((context.values->style == LITRYN_TYPOGRAPHY_ITALIC) ==
                              (inside && name == 1));
                    }
                }

                litryn_text_itemization_destroy(report.result);
                litryn_typography_destroy(typography);
                destroy(&f);
            }
    }
    return true;
}

static bool block_style_paragraphs(void)
{
    const char source[] = "Before.\n\n\\block{First.\n\nSecond.}\n\nAfter.";
    const size_t starts[] = {0, 7, 13, 20};
    const size_t lengths[] = {7, 6, 7, 6};
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        fixture f;
        CHECK(create(&f, source, mode));
        litryn_typography_result *typography;
        CHECK(resolve(&f, &typography));
        litryn_text_itemize_report report;
        litryn_text_itemization_view v;
        CHECK(itemize(&f, typography, &report, &v));
        CHECK(v.paragraph_count == 4 && logical(&v, "Before.First.Second.After."));
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(litryn_text_paragraph_get(&v, i).logical_start == starts[i] &&
                  litryn_text_paragraph_get(&v, i).logical_length == lengths[i]);
            litryn_authored_node_info info;
            CHECK(litryn_authored_result_node(f.authored, litryn_text_paragraph_get(&v, i).owner,
                                              &info) == LITRYN_OK);
            CHECK(info.kind == LITRYN_AUTHORED_PARAGRAPH);
        }
        CHECK(coverage(&v));
        litryn_text_itemization_destroy(report.result);
        litryn_typography_destroy(typography);
        destroy(&f);
    }
    return true;
}

static bool suppliers(void)
{
    const char *sources[] = {"a \\strong{ b}", "a\\strong{ } b", "a \\format(font-weight:700){ b}",
                             "a\\format(font-weight:700){ } b"};
    const size_t first_starts[] = {1, 9, 1, 26};
    const size_t second_starts[] = {10, 11, 27, 28};
    for (size_t k = 0; k < 4; ++k)
    {
        fixture f;
        CHECK(create(&f, sources[k], 0));
        litryn_typography_result *typography;
        CHECK(resolve(&f, &typography));
        litryn_text_itemize_report report;
        litryn_text_itemization_view v;
        CHECK(itemize(&f, typography, &report, &v));
        CHECK(logical(&v, "a b"));
        CHECK(coverage(&v));
        CHECK(v.item_count == 3 && litryn_text_item_get(&v, 1).mapping_count == 2);
        const size_t first_index = litryn_text_item_get(&v, 1).first_mapping;
        const litryn_text_mapping first_value = litryn_text_mapping_get(&v, first_index);
        const litryn_text_mapping second_value = litryn_text_mapping_get(&v, first_index + 1);
        const litryn_text_mapping *first = &first_value;
        const litryn_text_mapping *second = &second_value;
        CHECK(first->origin.start == first_starts[k] && first->origin.length == 1);
        CHECK(second->origin.start == second_starts[k] && second->origin.length == 1);
        CHECK(first->logical_start == 1 && first->logical_length == 1);
        CHECK(second->logical_start == 1 && second->logical_length == 1);
        litryn_typography_context context;
        CHECK(litryn_typography_get_context(typography, litryn_text_item_get(&v, 1).context,
                                            &context) == LITRYN_OK);
        CHECK(context.values->weight ==
              (k % 2 == 0 ? LITRYN_TYPOGRAPHY_NORMAL_WEIGHT : LITRYN_TYPOGRAPHY_BOLD));
        litryn_text_itemization_destroy(report.result);
        litryn_typography_destroy(typography);
        destroy(&f);
    }
    return true;
}

/* A mapping's supplier is found without reading its paragraph's others: what finding them reads
 * grows with the mappings, however many Texts a paragraph is set from. */
static bool supplier_searches(void)
{
    static const size_t counts[] = {8, 64, 1024};
    for (size_t k = 0; k < sizeof(counts) / sizeof(counts[0]); ++k)
    {
        char text[32768];
        size_t used = 0;
        for (size_t i = 0; i < counts[k] && used < sizeof(text); ++i)
        {
            used += (size_t)snprintf(text + used, sizeof(text) - used, "a \\strong{b%zu} ", i);
        }
        CHECK(used < sizeof(text));
        fixture f;
        CHECK(create(&f, text, 0));
        litryn_typography_result *typography;
        CHECK(resolve(&f, &typography));
        litryn_text_itemize_report report;
        litryn_text_itemization_view v;
        CHECK(itemize(&f, typography, &report, &v));
        CHECK(coverage(&v) && v.paragraph_count == 1);
        const litryn_text_itemize_work *w = &report.work;
        printf("%zu Strong words: %zu mappings, %zu suppliers read to find theirs\n", counts[k],
               w->mapping_pieces, w->suppliers_compared);
        CHECK(w->mapping_pieces >= 2 * counts[k] && w->suppliers_compared >= w->mapping_pieces &&
              w->suppliers_compared <= 8 * w->mapping_pieces);
        litryn_text_itemization_destroy(report.result);
        litryn_typography_destroy(typography);
        destroy(&f);
    }
    return true;
}

/* A backward walk of an unfinished sequence visits just the waiting
 * parts present, in reverse order, with the same offsets as a forward walk. */
static bool waiting_chunks(const litryn_text_sequence *s)
{
    litryn_text_cursor c = {0};
    CHECK(litryn_text_sequence_count(s) >= 2);
    const litryn_text_part *a = litryn_text_place_at(&c, s, 0)->part;
    const litryn_text_part *b = litryn_text_place_at(&c, s, 1)->part;
    for (unsigned mask = 0; mask < 4; ++mask)
    {
        const litryn_text_build build = {.before.part = mask & 1 ? a : NULL,
                                         .last.part = mask & 2 ? b : NULL};
        litryn_text_back k = {0};
        if (build.last.part)
        {
            CHECK(litryn_text_build_back(&build, &k) && k.at.part == b &&
                  k.at.index == (build.before.part != NULL) &&
                  k.at.logical == (build.before.part ? a->chunk->byte_count : 0));
        }
        if (build.before.part)
        {
            CHECK(litryn_text_build_back(&build, &k) && k.at.part == a && !k.at.index &&
                  !k.at.logical && !k.at.item && !k.at.mapping);
        }
        CHECK(!litryn_text_build_back(&build, &k));
    }
    return true;
}

/* The text's bytes are its chunks': a range lies together exactly where one paragraph holds it,
 * and a cursor finds it from wherever it stood; a soft hyphen is one chunk's and so the text's. */
static bool byte_ranges(void)
{
    litryn_text_cursor empty = {0};
    CHECK(!litryn_text_sequence_text(NULL, &empty, 0, 0));

    static const struct
    {
        const char *source, *text;
        size_t soft; /* The paragraph with a soft hyphen: SIZE_MAX none. */
    } table[] = {{"abc\n\nde\n\nf\xc2\xadg", "abcdef\xc2\xadg", 2},
                 {"\xc3\xad\xc3\xad\n\nab",
                  "\xc3\xad\xc3\xad"
                  "ab",
                  SIZE_MAX}};

    for (size_t k = 0; k < sizeof(table) / sizeof(*table); ++k)
    {
        fixture f;
        CHECK(create(&f, table[k].source, 0));
        litryn_typography_result *typography;
        CHECK(resolve(&f, &typography));
        litryn_text_itemize_report report;
        litryn_text_itemization_view v;
        CHECK(itemize(&f, typography, &report, &v) && logical(&v, table[k].text));
        CHECK(waiting_chunks(v.chunks));
        for (size_t from = 0; from <= v.utf8_length + 1; ++from)
        {
            for (size_t to = from; to <= v.utf8_length + 1; ++to)
            {
                bool together = false;
                for (size_t i = 0; i < v.paragraph_count; ++i)
                {
                    const litryn_text_paragraph p = litryn_text_paragraph_get(&v, i);
                    together = together || (from >= p.logical_start &&
                                            to <= p.logical_start + p.logical_length);
                }
                for (size_t start = 0; start < v.chunk_count; ++start)
                {
                    litryn_text_cursor at = {0};
                    (void)litryn_text_cursor_seek(&at, v.chunks, start);
                    const unsigned char *bytes = litryn_text_bytes_at(&v, &at, from, to - from);
                    CHECK((bytes != NULL) == together);
                    CHECK(!bytes || !memcmp(bytes, table[k].text + from, to - from));
                }
            }
        }
        CHECK(litryn_text_sequence_has_soft_hyphens(v.chunks) == (table[k].soft != SIZE_MAX));
        for (size_t i = 0; i < v.paragraph_count; ++i)
        {
            litryn_text_cursor at = {0};
            CHECK(litryn_text_place_at(&at, v.chunks, i)->chunk->soft_hyphen ==
                  (i == table[k].soft));
        }
        litryn_text_itemization_destroy(report.result);
        litryn_typography_destroy(typography);
        destroy(&f);
    }
    return true;
}

/* Held chunks outlive their itemization: they read every position as the itemization did,
 * and their last holder frees them. */
static bool chunks_outlive(void)
{
    fixture f;
    CHECK(create(&f, "  a \\strong{ b\\space()é} \\newline() c\n\nd e  ", 2));
    litryn_typography_result *typography;
    CHECK(resolve(&f, &typography));
    test_allocator_state state = {0};
    litryn_text_itemize_report report;
    CHECK(litryn_text_itemize(test_allocator_make(&state), f.source, source_id, typography,
                              &report) == LITRYN_OK &&
          report.outcome == LITRYN_TEXT_ITEMIZED);
    litryn_text_itemization_view v;
    CHECK(litryn_text_itemization_get(report.result, &v) == LITRYN_OK);
    const litryn_text_sequence *chunks = litryn_text_itemization_chunks(report.result);
    CHECK(chunks && litryn_text_sequence_made_with(chunks, test_allocator_make(&state)));

    enum
    {
        AT = 48
    };

    bool found[AT];
    size_t positions[AT];
    for (size_t at = 0; at < AT; ++at)
    {
        positions[at] = 0;
        found[at] = litryn_text_source_position(v.chunks, at, &positions[at], NULL);
    }
    litryn_text_sequence_hold(chunks);
    litryn_text_itemization_destroy(report.result);
    CHECK(state.live_count);
    for (size_t at = 0; at < AT; ++at)
    {
        size_t position = 0;
        CHECK(litryn_text_source_position(chunks, at, &position, NULL) == found[at] &&
              (!found[at] || position == positions[at]));
    }
    litryn_text_sequence_drop(chunks);
    CHECK(state.live_count == 0 && !state.metadata_error);
    litryn_typography_destroy(typography);
    destroy(&f);
    return true;
}

static bool text_token(void *user, litryn_authored_handle text, litryn_u64 *token)
{
    (void)user;
    *token = (litryn_u64)text.index + 1;
    return true;
}

/* The context a Text's own is in. */
static size_t context_round(const litryn_typography_result *typography, size_t at)
{
    return litryn_typography_parent(litryn_typography_store_of(typography),
                                    litryn_typography_context_at(typography, at), at);
}

/* A text of one paragraph with that parted before each of its Texts that `chosen` has a bit for,
 * where it may be, a space being the paragraph's own, and `parted` has one for each it was parted
 * before; the chunks of `last` offered unless it is NULL. */
static bool itemize_parted(const fixture *f, const litryn_typography_result *typography,
                           litryn_u32 chosen, const litryn_text_sequence *last,
                           litryn_text_itemize_report *out, litryn_u32 *parted)
{
    litryn_text_flow_builder b = {.source = f->source, .locate = text_token};
    CHECK(litryn_text_flow_init(&b, litryn_allocator_system(), typography) == LITRYN_OK);
    CHECK(litryn_text_flow_offer(&b, last, 0, litryn_text_sequence_count(last)) == LITRYN_OK);
    litryn_authored_handle text = litryn_authored_handle_null();
    size_t texts = 0;
    size_t own = SIZE_MAX; /* The paragraph's context, made before those of what is in it. */
    *parted = 0;
    for (size_t i = 0; i < litryn_typography_fragment_count(typography); ++i)
    {
        litryn_typography_fragment fragment;
        CHECK(litryn_typography_get_fragment(typography, i, &fragment) == LITRYN_OK);
        const size_t in = context_round(typography, fragment.context);
        own = in < own ? in : own;
    }
    for (size_t i = 0; i < litryn_typography_fragment_count(typography); ++i)
    {
        litryn_typography_fragment fragment;
        CHECK(litryn_typography_get_fragment(typography, i, &fragment) == LITRYN_OK);
        if (!litryn_authored_handle_equal(fragment.text, text))
        {
            text = fragment.text;
            litryn_text_flow_next next = LITRYN_TEXT_FLOW_OTHER;
            bool here = false;
            if (chosen >> texts & 1u)
            {
                CHECK(litryn_text_flow_begins(f->authored, source_id, f->source, text, &next) ==
                      LITRYN_OK);
                if (next == LITRYN_TEXT_FLOW_SPACE &&
                    context_round(typography, fragment.context) != own)
                    next = LITRYN_TEXT_FLOW_OTHER;
                CHECK(litryn_text_flow_part(&b, next, own, &here) == LITRYN_OK);
            }
            *parted |= (litryn_u32)here << texts++;
            CHECK(texts < 32);
        }
        CHECK(litryn_text_flow_fragment(&b, &fragment) == LITRYN_OK);
    }
    CHECK(litryn_text_flow_finish(&b) == LITRYN_OK && b.report.outcome == LITRYN_TEXT_ITEMIZED);
    CHECK(litryn_text_itemization_seal(b.result) == LITRYN_OK);
    litryn_text_flow_release(&b);
    *out = b.report;
    out->result = b.result;
    return true;
}

/* A parted paragraph's chunks: how many can be kept. Each goes on with the one before it on one
 * side of a space that shows, and none is without text. */
static size_t parts_beside_spaces(const litryn_text_sequence *chunks)
{
    litryn_text_cursor at = {0};
    const litryn_text_chunk *last = NULL;
    size_t keepable = 0;
    for (size_t i = 0; i + 1 < litryn_text_sequence_count(chunks); ++i)
    {
        const litryn_text_chunk *c = litryn_text_place_at(&at, chunks, i)->chunk;
        CHECK(c->goes_on == (i != 0) && c->byte_count);
        CHECK(!last ||
              (last->parted && (last->bytes[last->byte_count - 1] == ' ') != (c->bytes[0] == ' ')));
        keepable += c->keepable;
        last = c;
    }
    CHECK(last && !last->parted);
    return keepable;
}

/* A paragraph parted is read as one that is not, wherever it is, and before no Text but those where
 * a space of its own that shows is a grapheme and a word's end or beginning of its own: with a
 * space before a character of a word or a space it begins with, never both. */
static bool parted_paragraphs(void)
{
    static const struct
    {
        const char *text, *places; /* 1 for each Text it may be parted before. */
    } all[] = {
        {"one \\strong{two} three\\strong{ four} five", "01101"},
        {"a\\strong{b }\\strong{c} \\emph{d }e", "000010"},
        {"a\\strong{b } \\emph{c} d", "00001"},
        {"a\\strong{b} \\strong{ c}  d\\emph{e} f", "0000101"},
        {"a\\newline()\\strong{ b} \\emph{c} d", "00011"},
        {"\\tab() \\strong{a} \\strong{b\\tab()}  c", "00010"},
        {"a \\strong{\xcc\x81x} e\\strong{ \xcc\x81} y", "00101"},
        {"\xd8\x80\\strong{ 12} \\strong{\xd8\x80} 3", "00010"},
        {"a \\strong{b}\xe2\x80\xae c \\strong{d} e", "01000"},
        {"a \\strong{\\#1}\\strong{ \\#2} \\{", "0101"},
        {"a\n\\strong{b}\nc\\verb{ d} \\strong{e} f", "0110011"},
        {"\\emph{ } a\\emph{\\space(em)} \\emph{b} c", "000001"},
    };

    for (size_t k = 0; k < sizeof(all) / sizeof(*all); ++k)
    {
        fixture f;
        CHECK(create(&f, all[k].text, 1));
        litryn_typography_result *typography;
        CHECK(resolve(&f, &typography));
        const litryn_u32 count = (litryn_u32)strlen(all[k].places);
        litryn_u32 places = 0;
        for (litryn_u32 i = 0; i < count; ++i)
        {
            places |= (litryn_u32)(all[k].places[i] == '1') << i;
        }
        litryn_text_itemize_report whole;
        litryn_text_itemize_report every;
        litryn_u32 parted;
        CHECK(itemize_parted(&f, typography, 0, NULL, &whole, &parted) && !parted);
        CHECK(itemize_parted(&f, typography, UINT32_MAX, NULL, &every, &parted));
        if (parted != places)
        {
            fprintf(stderr, "[%s] parted at %x\n", all[k].text, (unsigned)parted);
        }
        CHECK(parted == places);
        const litryn_text_sequence *last = litryn_text_itemization_chunks(every.result);
        const size_t keepable = parts_beside_spaces(last);
        for (litryn_u32 chosen = 0; chosen < 1u << count; ++chosen)
        {
            litryn_text_itemize_report made;
            CHECK(itemize_parted(&f, typography, chosen, last, &made, &parted));
            CHECK(parted == (chosen & places) &&
                  litryn_text_itemization_equal(made.result, whole.result));
            const litryn_text_sequence *chunks = litryn_text_itemization_chunks(made.result);
            const size_t could = parts_beside_spaces(chunks);
            const size_t kept = made.work.kept_chunks;
            /* Where it was asked in vain, what stood before that is read again. */
            const bool good = (parted != places || could == keepable) &&
                              (chosen != places ? kept <= could : kept == keepable);
            if (!good)
                fprintf(stderr, "[%s] parted at %x: %zu of %zu kept, %zu before\n", all[k].text,
                        (unsigned)parted, kept, could, keepable);
            CHECK(good);
            litryn_text_itemization_destroy(made.result);
        }
        litryn_text_itemization_destroy(every.result);
        litryn_text_itemization_destroy(whole.result);
        litryn_typography_destroy(typography);
        destroy(&f);
    }
    return true;
}

static bool lifetime_failures(void)
{
    fixture f;
    CHECK(create(&f, "  a \\strong{ b\\space()é} \\newline() c  ", 2));
    litryn_typography_result *typography;
    CHECK(resolve(&f, &typography));
    test_allocator_state state = {0};
    litryn_text_itemize_report report;
    CHECK(litryn_text_itemize(test_allocator_make(&state), f.source, source_id, typography,
                              &report) == LITRYN_OK);
    CHECK(report.outcome == LITRYN_TEXT_ITEMIZED);
    size_t attempts = state.attempts;
    litryn_text_itemization_destroy(report.result);
    CHECK(state.live_count == 0 && !state.metadata_error);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        state = (test_allocator_state){.fail_on_attempt = fail};
        litryn_text_itemize_report sentinel;
        memset(&sentinel, 0xa5, sizeof(sentinel));
        report = sentinel;
        CHECK(litryn_text_itemize(test_allocator_make(&state), f.source, source_id, typography,
                                  &report) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(memcmp(&report, &sentinel, sizeof(report)) == 0);
        CHECK(state.live_count == 0 && !state.metadata_error);
        state.fail_on_attempt = 0;
        CHECK(litryn_text_itemize(test_allocator_make(&state), f.source, source_id, typography,
                                  &report) == LITRYN_OK);
        CHECK(report.outcome == LITRYN_TEXT_ITEMIZED);
        litryn_text_itemization_destroy(report.result);
        CHECK(state.live_count == 0 && !state.metadata_error);
    }
    litryn_text_itemize_report sentinel;
    memset(&sentinel, 0xa5, sizeof(sentinel));
    report = sentinel;
    CHECK(litryn_text_itemize(litryn_allocator_system(), f.source, (litryn_source_id){999},
                              typography, &report) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(memcmp(&report, &sentinel, sizeof(report)) == 0);
    litryn_text_itemization_view v;
    CHECK(itemize(&f, typography, &report, &v));
    const litryn_source_edit edit = {
        .start = 0, .delete_length = 1, .insert = "!", .insert_length = 1};
    CHECK(litryn_source_apply(f.source, litryn_source_revision(f.source), &edit, 1) == LITRYN_OK);
    litryn_text_itemize_report stale = sentinel;
    CHECK(litryn_text_itemize(litryn_allocator_system(), f.source, source_id, typography, &stale) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(memcmp(&stale, &sentinel, sizeof(stale)) == 0);
    litryn_source_destroy(f.source);
    f.source = NULL;
    litryn_syntax_tree_destroy(f.syntax);
    f.syntax = NULL;
    litryn_token_stream_destroy(f.tokens);
    f.tokens = NULL;
    CHECK(litryn_text_itemization_get(report.result, &v) == LITRYN_OK);
    CHECK(logical(&v, "a b é\nc"));
    CHECK(coverage(&v));
    CHECK(v.paragraph_count == 1 && v.source.id.value == source_id.value);
    litryn_text_itemization_destroy(report.result);
    litryn_typography_destroy(typography);
    destroy(&f);
    return true;
}

static bool work(void)
{
    const char *targets[] = {
        "a \\strong{ b\\space()c} \\newline()d", "\\block{a \\strong{b}\n\n\\strong{b} z}",
        ("\\block(font-weight: "
         "700){a b\n\nb\n\nb\n\nb\n\nb\n\nb\n\nb\n\nb\n\nb\n\nb\n\nb\n\nb\n\nb\n\nb\n\nb\n\nb z}")};
    const char *logical_text[] = {"a b c\nd", "a bb z", "a bbbbbbbbbbbbbbbb z"};
    const size_t paragraphs[] = {1, 2, 16};
    for (size_t shape = 0; shape < 3; ++shape)
    {
        litryn_text_itemize_work expected = {0};
        size_t allocations = 0;
        const size_t sizes[] = {0, 100, 1000};
        for (unsigned mode = 0; mode < 2; ++mode)
        {
            for (size_t n = 0; n < 3; ++n)
            {
                char text[20000];
                size_t used = 0;
                for (size_t i = 0; i < sizes[n]; ++i)
                {
                    memcpy(text + used, "other\n\n", 7);
                    used += 7;
                }
                const char *target = targets[shape];
                memcpy(text + used, target, strlen(target));
                used += strlen(target);
                for (size_t i = 0; i < sizes[n]; ++i)
                {
                    memcpy(text + used, "\n\nother", 7);
                    used += 7;
                }
                text[used] = 0;
                fixture f;
                CHECK(create(&f, text, mode));
                litryn_typography_edge path = {.index = sizes[n]};
                litryn_typography_request request = request_for(&f);
                request.path = &path;
                request.path_length = 1;
                litryn_typography_resolution resolved;
                CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &resolved) ==
                      LITRYN_OK);
                CHECK(resolved.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
                test_allocator_state state = {0};
                litryn_text_itemize_report report;
                CHECK(litryn_text_itemize(test_allocator_make(&state), f.source, source_id,
                                          resolved.result, &report) == LITRYN_OK);
                CHECK(report.outcome == LITRYN_TEXT_ITEMIZED);
                litryn_text_itemization_view v;
                CHECK(litryn_text_itemization_get(report.result, &v) == LITRYN_OK);
                CHECK(logical(&v, logical_text[shape]) && v.paragraph_count == paragraphs[shape] &&
                      coverage(&v));
                /* Which places a supplier's table has free follows from its Texts' numbers. */
                CHECK(report.work.suppliers_compared <= 8 * report.work.mapping_pieces);
                report.work.suppliers_compared = 0;
                if (n == 0 && mode == 0)
                {
                    expected = report.work;
                    allocations = state.attempts;
                }
                CHECK(memcmp(&expected, &report.work, sizeof(expected)) == 0 &&
                      allocations == state.attempts);
                printf("itemization paragraphs=%zu unrelated=%zu backend=%u contexts=%zu "
                       "fragments=%zu bytes=%zu "
                       "logical=%zu items=%zu maps=%zu stack=%zu allocations=%zu\n",
                       paragraphs[shape], sizes[n], mode, report.work.contexts,
                       report.work.fragments, report.work.source_bytes, report.work.logical_bytes,
                       report.work.items, report.work.mapping_pieces, report.work.stack_peak,
                       state.attempts);
                litryn_text_itemization_destroy(report.result);
                CHECK(state.live_count == 0);
                litryn_typography_destroy(resolved.result);
                destroy(&f);
            }
        }
    }
    return true;
}

static bool full_body_failures(void)
{
    char text[4096];
    size_t used = 0;
    for (size_t i = 0; i < 32; ++i)
    {
        const char paragraph[] = "a \\emph{ b\\space()é}  ";
        memcpy(text + used, paragraph, sizeof(paragraph) - 1);
        used += sizeof(paragraph) - 1;
        if (i != 31)
        {
            text[used++] = '\n';
            text[used++] = '\n';
        }
    }
    text[used] = 0;
    fixture f;
    CHECK(create(&f, text, 0));
    litryn_typography_result *typography;
    CHECK(resolve(&f, &typography));
    test_allocator_state state = {0};
    litryn_text_itemize_report report;
    CHECK(litryn_text_itemize(test_allocator_make(&state), f.source, source_id, typography,
                              &report) == LITRYN_OK);
    CHECK(report.outcome == LITRYN_TEXT_ITEMIZED);
    size_t attempts = state.attempts;
    litryn_text_itemization_view v;
    CHECK(litryn_text_itemization_get(report.result, &v) == LITRYN_OK);
    CHECK(v.paragraph_count == 32 && coverage(&v));
    for (size_t i = 0; i < 32; ++i)
    {
        CHECK(text_reads(&v, i * 6, "a b é", 6));
        CHECK(litryn_text_paragraph_get(&v, i).logical_start == i * 6 &&
              litryn_text_paragraph_get(&v, i).logical_length == 6);
        CHECK(memcmp(text_at(&v, i * 6), "a b é", 6) == 0);
        CHECK(litryn_text_paragraph_get(&v, i).item_count == 6 &&
              litryn_text_paragraph_get(&v, i).mapping_count == 7);
    }
    litryn_text_itemization_destroy(report.result);
    CHECK(state.live_count == 0 && !state.metadata_error);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        state = (test_allocator_state){.fail_on_attempt = fail};
        litryn_text_itemize_report sentinel;
        memset(&sentinel, 0xa5, sizeof(sentinel));
        report = sentinel;
        CHECK(litryn_text_itemize(test_allocator_make(&state), f.source, source_id, typography,
                                  &report) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(memcmp(&report, &sentinel, sizeof(report)) == 0 && state.live_count == 0 &&
              !state.metadata_error);
    }
    litryn_typography_destroy(typography);
    destroy(&f);
    return true;
}

static bool depth_and_partial(void)
{
    char text[2048];
    size_t used = 0;
    for (size_t i = 0; i < 30; ++i)
    {
        memcpy(text + used, "\\strong{", 8);
        used += 8;
    }
    text[used++] = 'x';
    for (size_t i = 0; i < 30; ++i)
    {
        text[used++] = '}';
    }
    text[used] = 0;
    fixture f;
    CHECK(create(&f, text, 0));
    litryn_typography_result *typography;
    CHECK(resolve(&f, &typography));
    litryn_text_itemize_report report;
    litryn_text_itemization_view v;
    CHECK(itemize(&f, typography, &report, &v));
    CHECK(logical(&v, "x"));
    CHECK(report.work.stack_peak >= 30);
    test_allocator_state deep = {0};
    litryn_text_itemize_report staged;
    CHECK(litryn_text_itemize(test_allocator_make(&deep), f.source, source_id, typography,
                              &staged) == LITRYN_OK);
    const size_t attempts = deep.attempts;
    litryn_text_itemization_destroy(staged.result);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        deep = (test_allocator_state){.fail_on_attempt = fail};
        litryn_text_itemize_report sentinel;
        memset(&sentinel, 0xa5, sizeof(sentinel));
        staged = sentinel;
        CHECK(litryn_text_itemize(test_allocator_make(&deep), f.source, source_id, typography,
                                  &staged) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(memcmp(&staged, &sentinel, sizeof(staged)) == 0 && deep.live_count == 0 &&
              !deep.metadata_error);
    }

    litryn_text_itemization_destroy(report.result);
    litryn_typography_destroy(typography);
    destroy(&f);

    used = 0;
    for (size_t i = 0; i < 10; ++i)
    {
        memcpy(text + used, "\\format{\\emph{\\format{", 22);
        used += 22;
    }
    text[used++] = 'x';
    for (size_t i = 0; i < 30; ++i)
    {
        text[used++] = '}';
    }
    text[used] = 0;
    CHECK(create(&f, text, 0));
    CHECK(resolve(&f, &typography));
    CHECK(itemize(&f, typography, &report, &v));
    CHECK(logical(&v, "x") && coverage(&v));
    CHECK(v.paragraph_count == 1 && report.work.stack_peak >= 30);
    litryn_text_itemization_destroy(report.result);
    litryn_typography_destroy(typography);
    destroy(&f);
    const char *partial[] = {
        "left\\strong{middle}right", "left\\strong{middle}\n\n\\strong{next}right",
        "left\\emph{middle}\n\n\\emph{next}right", "left\\format{middle}\n\n\\format{next}right",
        "left\\format(font-weight: 700){middle}\n\n\\format(font-weight: 700){next}right"};
    for (size_t i = 0; i < sizeof(partial) / sizeof(partial[0]); ++i)
    {
        CHECK(create(&f, partial[i], (unsigned)(i % 3)));
        const litryn_typography_edge path[] = {{.index = 0}, {.index = 1}};
        litryn_typography_request request = request_for(&f);
        request.path = path;
        request.path_length = 2;
        litryn_typography_resolution resolution;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &resolution) ==
              LITRYN_OK);
        CHECK(resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
        CHECK(litryn_text_itemize(litryn_allocator_system(), f.source, source_id, resolution.result,
                                  &report) == LITRYN_OK);
        CHECK(report.outcome == LITRYN_TEXT_ITEMIZE_INCOMPLETE_PARAGRAPH && report.result == NULL);
        litryn_typography_destroy(resolution.result);
        destroy(&f);
    }
    return true;
}

static bool document_defaults(void)
{
    const char *sources[] = {
        "\\style(basic, font-size: 11pt)\n\\document(style: basic)\n\n"
        "Before \\strong{A.}\n\n\\strong{B.} after.",
        "Before \\strong{A.}\n\n\\strong{B.} after.\n\n\\style(basic, font-size: "
        "11pt)\n\\document(style: basic)"};
    for (unsigned mode = 0; mode < 3; ++mode)
        for (size_t position = 0; position < 2; ++position)
        {
            fixture f;
            CHECK(create(&f, sources[position], mode));
            litryn_typography_result *typography;
            CHECK(resolve(&f, &typography));
            litryn_text_itemize_report report;
            litryn_text_itemization_view v;
            CHECK(itemize(&f, typography, &report, &v));
            CHECK(v.paragraph_count == 2 && logical(&v, "Before A.B. after."));
            CHECK(litryn_text_paragraph_get(&v, 0).logical_length == 9 &&
                  litryn_text_paragraph_get(&v, 1).logical_length == 9);
            CHECK(coverage(&v));
            const size_t declaration_start =
                (size_t)(strstr(sources[position], "\\style(basic") - sources[position]);
            const size_t declaration_length =
                strlen("\\style(basic, font-size: 11pt)\n\\document(style: basic)");
            for (size_t i = 0; i < v.mapping_count; ++i)
            {
                const litryn_text_mapping m = litryn_text_mapping_get(&v, i);
                CHECK(m.origin.start + m.origin.length <= declaration_start ||
                      m.origin.start >= declaration_start + declaration_length);
                litryn_typography_context c;
                CHECK(litryn_typography_get_context(typography, m.context, &c) == LITRYN_OK);
                CHECK(c.values->font_size.absolute.numerator == 11 &&
                      c.values->font_size.absolute.denominator == 72);
                CHECK(c.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].rank ==
                      LITRYN_TYPOGRAPHY_DOCUMENT_DEFAULT);
                if (m.logical_length != 0)
                {
                    const bool strong = m.logical_start >= 7 && m.logical_start < 11;
                    CHECK((c.values->weight == LITRYN_TYPOGRAPHY_BOLD) == strong);
                }
            }
            litryn_text_itemization_destroy(report.result);
            litryn_typography_destroy(typography);
            /* Checked ancestry includes the actual configuration slot; partial flow refuses. */
            const litryn_typography_edge path[] = {{.index = position == 0 ? 2u : 0u},
                                                   {.index = 0}};
            litryn_typography_request request = request_for(&f);
            request.path = path;
            request.path_length = 1;
            litryn_typography_resolution selected;
            CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &selected) ==
                      LITRYN_OK &&
                  selected.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
            CHECK(itemize(&f, selected.result, &report, &v));
            /* The first paragraph alone, as Enter splits its wrapper. */
            CHECK(v.paragraph_count == 1 && logical(&v, "Before A.") && coverage(&v));
            litryn_text_itemization_destroy(report.result);
            litryn_typography_destroy(selected.result);
            request.path_length = 2;
            CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &selected) ==
                      LITRYN_OK &&
                  selected.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
            CHECK(litryn_text_itemize(litryn_allocator_system(), f.source, source_id,
                                      selected.result, &report) == LITRYN_OK &&
                  report.outcome == LITRYN_TEXT_ITEMIZE_INCOMPLETE_PARAGRAPH &&
                  report.result == NULL);
            litryn_typography_destroy(selected.result);
            destroy(&f);
        }
    puts("PASS: text_itemize document defaults (canonical, reusable, fragmented)");
    return true;
}

/* A chunk's records packed when every number fits 32 bits, wide otherwise, read the same way:
 * the edges of each range and one past them. */
static bool packed_records(void)
{
    const litryn_text_mapping_record m = {.supplier = UINT32_MAX,
                                          .generated_start = 7,
                                          .generated_length = UINT32_MAX,
                                          .fragment_index = 9,
                                          .source_entry = UINT32_MAX,
                                          .origin_occurrence = 3,
                                          .origin_role = LITRYN_AUTHORED_ORIGIN_INSERTION_POINT,
                                          .origin_start = SIZE_MAX - (size_t)INT32_MAX,
                                          .origin_length = 5,
                                          .logical_start = UINT32_MAX,
                                          .logical_length = 11,
                                          .role = LITRYN_TEXT_ITEM_OBJECT};
    const litryn_text_item_record t = {.kind = LITRYN_TEXT_ITEM_HARD_BREAK,
                                       .suppression = LITRYN_TEXT_SUPPRESSION_FIXED_SPACE,
                                       .logical_start = UINT32_MAX,
                                       .logical_length = 2,
                                       .first_mapping = 0,
                                       .mapping_count = UINT32_MAX};
    litryn_text_mapping_packed pm;
    litryn_text_item_packed pt;
    CHECK(litryn_text_mapping_pack(&m, &pm) && litryn_text_item_pack(&t, &pt));
    const litryn_text_chunk packed = {
        .item_count = 1, .mapping_count = 1, .packed_items = &pt, .packed_mappings = &pm};
    const litryn_text_chunk wide = {
        .item_count = 1, .mapping_count = 1, .wide_items = &t, .wide_mappings = &m};
    const litryn_text_chunk *both[] = {&packed, &wide};
    for (size_t k = 0; k < 2; ++k)
    {
        const litryn_text_mapping_record a = litryn_text_chunk_mapping(both[k], 0);
        const litryn_text_item_record b = litryn_text_chunk_item(both[k], 0);
        CHECK(a.supplier == m.supplier && a.generated_start == m.generated_start &&
              a.generated_length == m.generated_length && a.fragment_index == m.fragment_index &&
              a.source_entry == m.source_entry && a.origin_occurrence == m.origin_occurrence &&
              a.origin_role == m.origin_role && a.origin_start == m.origin_start &&
              a.origin_length == m.origin_length && a.logical_start == m.logical_start &&
              a.logical_length == m.logical_length && a.role == m.role);
        CHECK(litryn_text_chunk_supplier(both[k], 0) == m.supplier);
        CHECK(b.kind == t.kind && b.suppression == t.suppression &&
              b.logical_start == t.logical_start && b.logical_length == t.logical_length &&
              b.first_mapping == t.first_mapping && b.mapping_count == t.mapping_count);
    }
    /* An origin start the most below its base and the most above it; with a wider size_t, one
     * past each too, which does not fit. */
#if SIZE_MAX > UINT32_MAX
    const size_t starts[] = {SIZE_MAX - (size_t)INT32_MAX, (size_t)INT32_MAX,
                             SIZE_MAX - (size_t)INT32_MAX - 1, (size_t)INT32_MAX + 1};
#else
    const size_t starts[] = {SIZE_MAX - (size_t)INT32_MAX, (size_t)INT32_MAX};
#endif
    for (size_t k = 0; k < sizeof(starts) / sizeof(*starts); ++k)
    {
        litryn_text_mapping_record x = m;
        x.origin_start = starts[k];
        const bool fits = litryn_text_mapping_pack(&x, &pm);
        CHECK(fits == (k < 2));
        const litryn_text_chunk one = {.mapping_count = 1, .packed_mappings = &pm};
        CHECK(!fits || litryn_text_chunk_mapping(&one, 0).origin_start == starts[k]);
    }
#if SIZE_MAX > UINT32_MAX
    litryn_text_mapping_record x = m;
    x.logical_length = (size_t)UINT32_MAX + 1;
    litryn_text_item_record y = t;
    y.first_mapping = (size_t)UINT32_MAX + 1;
    CHECK(!litryn_text_mapping_pack(&x, &pm) && !litryn_text_item_pack(&y, &pt));
#endif
    return true;
}

/* Keys that differ only above their low half, as a locator's page above its slot in that page or
 * a face above its glyph, spread over a table: half full, no key's probe passes 32 places. */
static bool hash_slots(void)
{
    enum
    {
        SLOTS = 8192
    };

    static litryn_u64 table[SLOTS];

    const struct
    {
        litryn_u64 high, low;
    } shapes[] = {{256, 16}, {64, 64}, {16, 256}};

    for (size_t s = 0; s < sizeof(shapes) / sizeof(*shapes); ++s)
    {
        memset(table, 0, sizeof(table));
        size_t longest = 0;
        for (litryn_u64 high = 1; high <= shapes[s].high; ++high)
        {
            for (litryn_u64 low = 0; low < shapes[s].low; ++low)
            {
                const litryn_u64 key = high << 32 | low;
                size_t at = litryn_hash_slot(key, SLOTS - 1);
                size_t probe = 1;
                while (table[at])
                {
                    at = (at + 1) & (SLOTS - 1);
                    ++probe;
                }
                table[at] = key;
                longest = probe > longest ? probe : longest;
            }
        }
        CHECK(longest <= 32);
    }
    return true;
}

/* Each of five records is kept, deleted or replaced by two fresh
 * records. Materialize the origin of each output independently. */
typedef struct successor
{
    litryn_edit_range runs[5];
    size_t records[10];
    size_t count, length;
} successor;

static successor make_successor(unsigned code)
{
    successor s = {0};
    for (size_t i = 0; i < 5; ++i, code /= 3)
    {
        const unsigned action = code % 3;
        if (!action)
        {
            s.records[s.length++] = i;
        }
        else
        {
            const size_t length = action == 1 ? 0 : 2;
            s.runs[s.count++] = (litryn_edit_range){i, i + 1, length};
            for (size_t j = 0; j < length; ++j)
            {
                s.records[s.length++] = SIZE_MAX;
            }
        }
    }
    return s;
}

static bool successive_edits(void)
{
    for (unsigned i = 0; i < 243; ++i)
    {
        const successor x = make_successor(i);
        for (unsigned j = 0; j < 243; ++j)
        {
            const successor y = make_successor(j);
            litryn_edit_walk left = litryn_edit_walk_of(x.runs, x.count);
            litryn_edit_walk right = litryn_edit_walk_of(y.runs, y.count);
            litryn_edit_range ranges[10];
            size_t count = 0;
            while (count < 10 && litryn_edit_between(&left, &right, &ranges[count]))
            {
                ++count;
            }
            size_t offsets[10];
            size_t kept;
            litryn_edit_index index;
            CHECK(litryn_edit_index_build(ranges, count, x.length, y.length, offsets, &index,
                                          &kept) == LITRYN_OK);
            size_t matches = 0;
            for (size_t at = 0; at < y.length; ++at)
            {
                size_t expected = SIZE_MAX;
                for (size_t k = 0; y.records[at] != SIZE_MAX && k < x.length; ++k)
                {
                    if (y.records[at] == x.records[k])
                    {
                        expected = k;
                        ++matches;
                    }
                }
                CHECK(litryn_edit_index_last(&index, at, NULL) == expected);
            }
            CHECK(kept == matches);
        }
    }
    return true;
}

/* The edit map: a number before the range stays, one inside it is the edit's, one at or past its
 * end moves by the growth (modular, shrinking too); an empty range is an insertion, a number at it
 * after it; an unstated space says nothing. */
static bool edit_indices(void)
{
    CHECK(successive_edits());
    /* Different edits of one sequence. The first removes records the
     * second replaces, then their distinct insertions shift the tail. */
    const litryn_edit_range left[] = {{1, 4, 0}, {6, 6, 2}, {10, 11, 0}};
    const litryn_edit_range right[] = {{2, 5, 2}, {8, 8, 1}, {10, 11, 0}};
    litryn_edit_walk a = litryn_edit_walk_of(left, 3);
    litryn_edit_walk b = litryn_edit_walk_of(right, 3);
    litryn_edit_range delta;
    CHECK(litryn_edit_between(&a, &b, &delta) && delta.start == 1 && delta.end == 2 &&
          delta.length == 3);
    CHECK(litryn_edit_between(&a, &b, &delta) && delta.start == 3 && delta.end == 5 &&
          !delta.length);
    CHECK(litryn_edit_between(&a, &b, &delta) && delta.start == 7 && delta.end == 7 &&
          delta.length == 1);
    CHECK(litryn_edit_between(&a, &b, &delta) && delta.start == 9 && delta.end == 9 &&
          !delta.length);
    CHECK(!litryn_edit_between(&a, &b, &delta));
    /* A deletion and an insertion at its end start at the same new number. */
    const litryn_edit_range runs[] = {{2, 5, 0}, {5, 5, 2}, {7, 8, 3}, {10, 11, 0}};
    size_t offsets[4], kept;
    litryn_edit_index index;
    CHECK(litryn_edit_index_build(runs, 4, 12, 12, offsets, &index, &kept) == LITRYN_OK);
    CHECK(kept == 7);
    size_t translated = 0;
    CHECK(litryn_edit_index_interval(&index, 0, 2, &translated) == LITRYN_EDIT_BEFORE &&
          translated == 0);
    CHECK(litryn_edit_index_interval(&index, 1, 2, &translated) == LITRYN_EDIT_INSIDE);
    CHECK(litryn_edit_index_interval(&index, 5, 2, &translated) == LITRYN_EDIT_AFTER &&
          translated == 4);
    CHECK(litryn_edit_index_interval(&index, 5, 3, &translated) == LITRYN_EDIT_INSIDE);
    litryn_edit_walk walk = litryn_edit_walk_of(runs, 4);
    for (size_t now = 0; now < 12; ++now)
    {
        const size_t old = litryn_edit_walk_from(&walk, now);
        size_t run = SIZE_MAX, back = SIZE_MAX;
        size_t places[2];
        CHECK(litryn_edit_index_last(&index, now, &run) == old);
        litryn_edit_index_places(&index, now, places);
        if (old == SIZE_MAX)
        {
            CHECK(run == (now < 4 ? 1u : 2u));
            /* 6 to 8 replaced 7 alone: the first and the last of them may be it. */
            CHECK(places[0] == (now == 6 ? 7u : SIZE_MAX) &&
                  places[1] == (now == 8 ? 7u : SIZE_MAX));
        }
        else
        {
            CHECK(litryn_edit_index_side(&index, old, &back) != LITRYN_EDIT_INSIDE && back == now);
            CHECK(places[0] == old && places[1] == SIZE_MAX);
        }
    }
    /* What a run made, 2 and 3 and 6 to 8, or strictly inside, where one made nothing: before 2
     * and before 11. */
    for (size_t from = 0; from <= 12; ++from)
    {
        for (size_t to = from; to <= 12; ++to)
        {
            bool made = false;
            for (size_t now = from; now < to; ++now)
            {
                made |= (now >= 2 && now < 4) || (now >= 6 && now < 9);
                made |= now > from && (now == 2 || now == 11);
            }
            CHECK(litryn_edit_index_meets(&index, from, to) == made);
        }
    }
    CHECK(litryn_edit_index_build(runs, 4, 12, 11, offsets, &index, &kept) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_edit_index_build(runs, 4, 10, 12, offsets, &index, &kept) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    const litryn_edit_range overlap[] = {{1, 4, 1}, {3, 6, 2}};
    CHECK(litryn_edit_index_build(overlap, 2, 6, 4, offsets, &index, &kept) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    const litryn_edit_range huge = {1, 1, SIZE_MAX};
    CHECK(litryn_edit_index_build(&huge, 1, 1, SIZE_MAX, offsets, &index, &kept) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_edit_index_build(NULL, 0, SIZE_MAX, SIZE_MAX, NULL, &index, &kept) == LITRYN_OK);
    CHECK(kept == SIZE_MAX && litryn_edit_index_last(&index, SIZE_MAX - 1, NULL) == SIZE_MAX - 1);
    return true;
}

/* Where last number `at` of a map's space lies against the edit, *now its number now. False where
 * the space is not known. */
static bool side_of(const litryn_edit_map *m, litryn_edit_space s, size_t at,
                    litryn_edit_side *side, size_t *now)
{
    const litryn_edit_index index = litryn_edit_map_index(m, s);
    if (!(m->known & (1u << s)))
    {
        return false;
    }
    *side = litryn_edit_index_side(&index, at, now);
    return true;
}

static bool edit_maps(void)
{
    test_allocator_state state = {0};
    litryn_edit_map m;
    litryn_edit_map_init(&m, test_allocator_make(&state));
    size_t now = 0;
    litryn_edit_side side = LITRYN_EDIT_INSIDE;
    CHECK(!side_of(&m, LITRYN_EDIT_SOURCE, 5, &side, &now));
    CHECK(litryn_edit_map_state(&m, LITRYN_EDIT_SOURCE, 10, 20, 13) == LITRYN_OK);
    CHECK(side_of(&m, LITRYN_EDIT_SOURCE, 9, &side, &now) && side == LITRYN_EDIT_BEFORE &&
          now == 9);
    CHECK(side_of(&m, LITRYN_EDIT_SOURCE, 10, &side, &now) && side == LITRYN_EDIT_INSIDE);
    CHECK(side_of(&m, LITRYN_EDIT_SOURCE, 19, &side, &now) && side == LITRYN_EDIT_INSIDE);
    CHECK(side_of(&m, LITRYN_EDIT_SOURCE, 20, &side, &now) && side == LITRYN_EDIT_AFTER &&
          now == 23);
    CHECK(litryn_edit_map_growth(&m, LITRYN_EDIT_SOURCE) == 3);
    CHECK(litryn_edit_map_state(&m, LITRYN_EDIT_LOGICAL, 10, 20, 4) == LITRYN_OK);
    CHECK(side_of(&m, LITRYN_EDIT_LOGICAL, 25, &side, &now) && side == LITRYN_EDIT_AFTER &&
          now == 19);
    CHECK(litryn_edit_map_growth(&m, LITRYN_EDIT_LOGICAL) == (size_t)-6);
    CHECK(litryn_edit_map_state(&m, LITRYN_EDIT_ITEMS, 7, 7, 2) == LITRYN_OK);
    CHECK(side_of(&m, LITRYN_EDIT_ITEMS, 6, &side, &now) && side == LITRYN_EDIT_BEFORE && now == 6);
    CHECK(side_of(&m, LITRYN_EDIT_ITEMS, 7, &side, &now) && side == LITRYN_EDIT_AFTER && now == 9);
    CHECK(!side_of(&m, LITRYN_EDIT_MAPPINGS, 7, &side, &now));
    /* A run beginning before the last one's end leaves the space unknown. */
    CHECK(litryn_edit_map_state(&m, LITRYN_EDIT_ITEMS, 6, 8, 1) == LITRYN_OK);
    CHECK(!side_of(&m, LITRYN_EDIT_ITEMS, 2, &side, &now));
    CHECK(litryn_edit_map_state(&m, LITRYN_EDIT_ITEMS, 9, 9, 1) == LITRYN_OK);
    CHECK(!side_of(&m, LITRYN_EDIT_ITEMS, 2, &side, &now));
    /* A fresh map knows no space and takes only the new runs. */
    litryn_edit_map_destroy(&m);
    CHECK(state.live_count == 0);
    litryn_edit_map_init(&m, test_allocator_make(&state));
    CHECK(!side_of(&m, LITRYN_EDIT_SOURCE, 5, &side, &now));
    CHECK(litryn_edit_map_state(&m, LITRYN_EDIT_ITEMS, 6, 8, 1) == LITRYN_OK);
    CHECK(side_of(&m, LITRYN_EDIT_ITEMS, 8, &side, &now) && side == LITRYN_EDIT_AFTER && now == 7);
    /* Settled, a space with no run is unchanged; one stated out of order is unknown still. */
    CHECK(litryn_edit_map_state(&m, LITRYN_EDIT_CHUNKS, 6, 8, 1) == LITRYN_OK);
    CHECK(litryn_edit_map_state(&m, LITRYN_EDIT_CHUNKS, 7, 9, 1) == LITRYN_OK);
    litryn_edit_map_settle(&m);
    CHECK(side_of(&m, LITRYN_EDIT_ITEMS, 8, &side, &now) && side == LITRYN_EDIT_AFTER && now == 7);
    CHECK(side_of(&m, LITRYN_EDIT_SOURCE, 5, &side, &now) && side == LITRYN_EDIT_BEFORE &&
          now == 5);
    CHECK(!side_of(&m, LITRYN_EDIT_CHUNKS, 2, &side, &now));
    /* As many runs as the edit made, each found by its side, the inverse and a walk agreeing with
     * the runs read in order: every tenth number replaced by three, an insertion of two at every
     * hundredth, and one of every fifth tenth deleted. With a storage failure at every growth, the
     * space is unknown and the failure returned. */
    for (size_t fail = 1;; ++fail)
    {
        litryn_edit_map_destroy(&m);
        CHECK(state.live_count == 0);
        state = (test_allocator_state){.fail_on_attempt = fail};
        litryn_edit_map_init(&m, test_allocator_make(&state));
        const size_t count = 600;
        litryn_result status = LITRYN_OK;
        for (size_t k = 0; status == LITRYN_OK && k < count; ++k)
        {
            const size_t at = 10 * k + 5;
            status = k % 10 == 0  ? litryn_edit_map_state(&m, LITRYN_EDIT_CHUNKS, at, at, 2)
                     : k % 5 == 0 ? litryn_edit_map_state(&m, LITRYN_EDIT_CHUNKS, at, at + 1, 0)
                                  : litryn_edit_map_state(&m, LITRYN_EDIT_CHUNKS, at, at + 1, 3);
        }
        if (status != LITRYN_OK)
        {
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(!side_of(&m, LITRYN_EDIT_CHUNKS, 1, &side, &now));
            continue;
        }
        size_t runs = 0;
        const litryn_edit_range *run = litryn_edit_map_runs(&m, LITRYN_EDIT_CHUNKS, &runs);
        CHECK(runs == count);
        litryn_edit_walk walk = litryn_edit_walk_of(run, runs);
        const litryn_edit_index index = litryn_edit_map_index(&m, LITRYN_EDIT_CHUNKS);
        size_t grown = 0;
        size_t k = 0;
        for (size_t old = 0; old < 10 * count + 20; ++old)
        {
            for (; k < runs && run[k].end <= old; ++k)
            {
                grown += run[k].length - (run[k].end - run[k].start);
            }
            const bool inside = k < runs && run[k].start <= old && old < run[k].end;
            CHECK(side_of(&m, LITRYN_EDIT_CHUNKS, old, &side, &now));
            CHECK(inside ? side == LITRYN_EDIT_INSIDE
                         : (side == (k ? LITRYN_EDIT_AFTER : LITRYN_EDIT_BEFORE) &&
                            now == old + grown));
            if (!inside)
            {
                CHECK(litryn_edit_index_last(&index, now, NULL) == old);
                CHECK(litryn_edit_walk_from(&walk, now) == old);
            }
        }
        CHECK(litryn_edit_map_growth(&m, LITRYN_EDIT_CHUNKS) == grown);
        /* What the runs made is no last number. */
        CHECK(litryn_edit_index_last(&index, run[1].start + 2, NULL) == SIZE_MAX);
        break;
    }
    litryn_edit_map_destroy(&m);
    CHECK(state.live_count == 0);
    return true;
}

int main(void)
{
    if (!hash_slots() || !presentation_flow() || !block_style_paragraphs() || !cases() ||
        !exact_maps() || !words_in_one_item() || !characters_are_told() ||
        !apart_at_every_place() || !runs_of_no_text() || !suppliers() || !supplier_searches() ||
        !lifetime_failures() || !chunks_outlive() || !parted_paragraphs() || !byte_ranges() ||
        !work() || !full_body_failures() || !depth_and_partial() || !document_defaults() ||
        !packed_records() || !edit_indices() || !edit_maps())
    {
        return 1;
    }
    puts("PASS: semantic paragraph itemization");
    return 0;
}
