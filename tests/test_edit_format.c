/* The formats of selected text as the source alone has them (edit_format.h): the commands round the
 * words and among them are read, one property is changed, and what then differs is written. What
 * text shows is taken here from the nearest command that writes the property. The evaluated text's
 * answers, with styles and built-in looks, are test_editor_session_formats.c's. */
#include "authored_update.h"
#include "edit_format.h"
#include "source_internal.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
/* The document a row's text stands in, which no change touches. */
#define LEAD "\xef\xbb\xbf-- keep\r\n"
#define PREFIX LEAD "\\paginate(t){"
#define SUFFIX "}\r\n"

typedef struct document
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_authored_handle content; /* The paginate's text. */
} document;

static void document_close(document *d)
{
    litryn_authored_result_destroy(d->authored);
    litryn_syntax_tree_destroy(d->syntax);
    litryn_token_stream_destroy(d->tokens);
    litryn_source_destroy(d->source);
    *d = (document){0};
}

/* The source read, its text's Content found. */
static bool document_read(document *d)
{
    const litryn_allocator allocator = litryn_allocator_system();
    const litryn_u64 revision = litryn_source_revision(d->source);
    CHECK(litryn_token_stream_create(allocator, &d->tokens) == LITRYN_OK &&
          litryn_token_stream_lex(d->tokens, d->source, revision) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &d->syntax) == LITRYN_OK &&
          litryn_syntax_tree_parse(d->syntax, d->source, d->tokens, revision) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(allocator, d->source, d->syntax, (litryn_source_id){1},
                                     &d->authored) == LITRYN_OK);
    d->content = litryn_authored_handle_null();
    for (litryn_authored_handle at = litryn_authored_handle_null();
         !litryn_authored_handle_is_valid(d->content) &&
         litryn_authored_result_next_node(d->authored, &at);)
    {
        litryn_authored_node_info info;
        litryn_authored_origin whole = {0};
        CHECK(litryn_authored_result_node(d->authored, at, &info) == LITRYN_OK);
        CHECK(info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
              litryn_edit_node_whole(d->authored, at, &whole) == LITRYN_OK);
        for (size_t i = 0; whole.start == sizeof(LEAD) - 1 && i < info.entry_count; ++i)
        {
            litryn_authored_entry entry;
            CHECK(litryn_authored_result_entry(d->authored, at, i, &entry) == LITRYN_OK);
            d->content =
                entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT ? entry.target : d->content;
        }
    }
    CHECK(litryn_authored_handle_is_valid(d->content));
    return true;
}

/* A document of `length` bytes; `apart`, its source is a piece to each byte. */
static bool document_open(document *d, const char *bytes, size_t length, bool apart)
{
    *d = (document){0};
    CHECK(litryn_source_create(litryn_allocator_system(), bytes, length, &d->source) == LITRYN_OK);
    for (size_t i = 0; apart && i < length; ++i)
    {
        const char other = (char)(bytes[i] ^ 1);
        litryn_source_edit change = {i, 1, &other, 1};
        CHECK(litryn_source_apply(d->source, litryn_source_revision(d->source), &change, 1) ==
              LITRYN_OK);
        change.insert = bytes + i;
        CHECK(litryn_source_apply(d->source, litryn_source_revision(d->source), &change, 1) ==
              LITRYN_OK);
    }
    CHECK(!apart || litryn_source_tree_piece_count(d->source) == length);
    return document_read(d);
}

/* What is asked, as "strong on", "strong off", "font-size 20pt", and "font-size" to take it away;
 * "link intro", and "unlink".
 */
static litryn_format_change asked_change(const char *asked)
{
    static const struct
    {
        const char *asked;
        litryn_format_change change;
    } marks[] = {

#define MARK(name, property, value, kind, on) \
    { \
        name, \
        { \
            property, (const unsigned char *)value, sizeof(value) - 1, LITRYN_FORMAT_##kind, on, \
                false \
        } \
    }
        MARK("strong on", "font-weight", "700", STRONG, true),
        MARK("strong off", "font-weight", "400", STRONG, false),
        MARK("emph on", "italic", "true", EMPHASIS, true),
        MARK("emph off", "italic", "false", EMPHASIS, false),
        MARK("strike on", "strike", "true", STRIKE, true),
        MARK("strike off", "strike", "false", STRIKE, false),
        MARK("superscript on", "script", "super", SUPERSCRIPT, true),
        MARK("superscript off", "script", "none", SUPERSCRIPT, false),
        MARK("subscript on", "script", "sub", SUBSCRIPT, true),
#undef MARK
    };
    for (size_t i = 0; i < COUNT(marks); ++i)
    {
        if (!strcmp(marks[i].asked, asked))
        {
            return marks[i].change;
        }
    }
    static char property[32]; /* The change borrows it until the next one is asked. */
    const char *const space = strchr(asked, ' ');
    const size_t length = space ? (size_t)(space - asked) : strlen(asked);
    const unsigned char *const value = (const unsigned char *)(space ? space + 1 : "");
    const bool link = !strncmp(asked, "link ", 5);
    if (link || !strcmp(asked, "unlink"))
    {
        return (litryn_format_change){.property = "target",
                                      .value = value,
                                      .length = strlen((const char *)value),
                                      .mark = LITRYN_FORMAT_LINK,
                                      .on = link};
    }
    memcpy(property, asked, length);
    property[length] = 0;
    return (litryn_format_change){.property = property,
                                  .value = value,
                                  .length = strlen((const char *)value),
                                  .mark = LITRYN_FORMAT_FORMAT,
                                  .on = true,
                                  .paragraphs = strcmp(property, "style") != 0};
}

/* Sets what each piece and command shows of the property: what the nearest command writes, and
 * outside them that no mark is on and no line is under the text. */
static litryn_result commands_show(litryn_format_text *t, const litryn_format_change *change)
{
    const bool off = change->length == 5 && !memcmp(change->value, "false", 5);
    t->base = !change->on || off ? LITRYN_FORMAT_YES : LITRYN_FORMAT_NO;
    for (size_t k = 0; k < t->scopes.length; ++k)
    {
        litryn_format_scope *const scope = (litryn_format_scope *)t->scopes.data + k;
        const unsigned char *value;
        size_t length;
        bool writes;
        const litryn_result r =
            litryn_format_scope_writes(t, k, change->property, &writes, &value, &length);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (writes && !value)
        {
            value = (const unsigned char *)litryn_format_mark_of(scope->kind).value;
            length = strlen((const char *)value);
        }
        const bool same = writes && length == change->length &&
                          (!length || !memcmp(value, change->value, length));
        scope->fact = (litryn_format_fact){
            .inside = writes ? same ? LITRYN_FORMAT_YES : LITRYN_FORMAT_NO
                      : scope->parent == LITRYN_FORMAT_NONE
                          ? t->base
                          : ((litryn_format_scope *)t->scopes.data + scope->parent)->fact.inside};
    }
    for (size_t i = 0; i < t->pieces.length; ++i)
    {
        litryn_format_piece *const p = (litryn_format_piece *)t->pieces.data + i;
        p->shown = p->scope == LITRYN_FORMAT_NONE
                       ? t->base
                       : ((litryn_format_scope *)t->scopes.data + p->scope)->fact.inside;
    }
    return LITRYN_OK;
}

/* What a change of [start, end) came to. */
typedef struct change_result
{
    litryn_vector edits, bytes;
    size_t selection[2];
    size_t read;         /* The pieces it read. */
    size_t asked, shown; /* The selected ones it can be of, and those that show it already. */
    bool made;           /* Whether they can take it. */
} change_result;

static void change_release(change_result *c)
{
    litryn_vector_destroy(&c->bytes);
    litryn_vector_destroy(&c->edits);
}

static litryn_result change_of(litryn_allocator allocator, const document *d, size_t start,
                               size_t end, const litryn_format_change *change, bool compact,
                               change_result *out)
{
    *out = (change_result){.selection = {LITRYN_FORMAT_NONE, LITRYN_FORMAT_NONE}};
    const litryn_format_text_request request = {.allocator = allocator,
                                                .source = d->source,
                                                .source_id = {1},
                                                .revision = litryn_source_revision(d->source),
                                                .syntax = d->syntax,
                                                .authored = d->authored,
                                                .content = d->content,
                                                .start = start,
                                                .end = end,
                                                .compact = compact};
    litryn_result r = litryn_vector_init(&out->edits, allocator, sizeof(litryn_source_edit),
                                         _Alignof(litryn_source_edit));
    r = r == LITRYN_OK ? litryn_vector_init(&out->bytes, allocator, 1, 1) : r;
    litryn_format_text text = {0};
    r = r == LITRYN_OK ? litryn_format_text_read(&request, &text) : r;
    r = r == LITRYN_OK ? commands_show(&text, change) : r;
    r = r == LITRYN_OK ? litryn_format_text_change(&text, change) : r;
    for (size_t i = 0; r == LITRYN_OK && i < text.pieces.length; ++i)
    {
        /* A link is changed whole, by a caret in it too. */
        const litryn_format_piece *const p = (const litryn_format_piece *)text.pieces.data + i;
        const bool takes = litryn_format_piece_takes(&text, p, change);
        out->asked += takes;
        out->shown += takes && p->shown == LITRYN_FORMAT_YES;
    }
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    r = r == LITRYN_OK
            ? litryn_format_text_edits(&text, &out->edits, &out->bytes, out->selection, &capability)
            : r;
    out->read = text.pieces.length;
    out->made = out->asked && capability == LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_format_text_destroy(&text);
    return r;
}

/* A text whose selection stands between two `|`, with them taken out, between the paginate's
 * braces; `¦` writes a `|` of its own. */
typedef struct marked_text
{
    char bytes[2048];
    size_t length, start, end;
} marked_text;

static marked_text marked(const char *text)
{
    static const char bar[] = "¦";
    marked_text out = {.length = sizeof(PREFIX) - 1};
    memcpy(out.bytes, PREFIX, out.length);
    size_t marks = 0;
    for (const char *at = text; *at; ++at)
    {
        if (*at == '|')
        {
            *(marks++ ? &out.end : &out.start) = out.length;
            continue;
        }
        CHECK(out.length < sizeof(out.bytes) - sizeof(SUFFIX));
        const bool own = !strncmp(at, bar, sizeof(bar) - 1);
        out.bytes[out.length++] = own ? '|' : *at;
        at += own ? sizeof(bar) - 2 : 0;
    }
    CHECK(marks == 2);
    memcpy(out.bytes + out.length, SUFFIX, sizeof(SUFFIX));
    out.length += sizeof(SUFFIX) - 1;
    return out;
}

static bool source_is(const litryn_source *source, const marked_text *want, const char *asked)
{
    char got[2048] = {0};
    const size_t length = litryn_source_length(source);
    CHECK(length < sizeof(got) &&
          litryn_source_copy(source, litryn_source_revision(source), 0, length, got) == LITRYN_OK);
    if (length != want->length || memcmp(got, want->bytes, length))
    {
        fprintf(stderr, "%s\n  want %s  got  %s", asked, want->bytes, got);
    }
    CHECK(length == want->length && !memcmp(got, want->bytes, length));
    return true;
}

typedef struct format_row
{
    const char *asked, *before;
    const char *after; /* NULL where the words cannot take it. */
} format_row;

static const format_row format_rows[] = {
    /* A command goes on, comes off, and is parted where the selection cuts it. */
    {"strong on", "|Hell|o", "\\strong{|Hell|}o"},
    {"emph on", "H|ell|o", "H\\emph{|ell|}o"},
    {"strike on", "Hell|o|", "Hell\\strike{|o|}"},
    {"strong on", "Hel|lo wo|rld", "Hel\\strong{|lo wo|}rld"},
    {"strong off", "a |word| b", "a |word| b"},
    {"strong on", "\\strong{|word|}", "\\strong{|word|}"},
    {"strong off", "\\strong{|Hello|}", "|Hello|"},
    {"strong off", "\\strong{|Hell|o}", "|Hell|\\strong{o}"},
    {"strong off", "\\strong{H|ello|}", "\\strong{H}|ello|"},
    {"emph off", "\\emph{H|ell|o}", "\\emph{H}|ell|\\emph{o}"},
    {"strong off", "\\strong{|1|}2. item", "|1|2. item"},
    {"strong off", "\\strong{|word|}\\page-number", "|word|\\page-number"},
    {"strong on", "|word| and \\page-number", "\\strong{|word|} and \\page-number"},
    {"strong on", "\\strong{bold} |word|", "\\strong{bold} \\strong{|word|}"},
    {"strong on", "\\strong{bold}|word|", "\\strong{bold|word|}"},
    {"strong on", "|word|\\strong{bold}", "\\strong{|word|bold}"},
    {"strong on", "\\strong{a}|b|\\strong{c}", "\\strong{a|b|c}"},
    {"strong on", "|a\\strong{b}c|", "\\strong{|abc|}"},
    {"strong on", "a |one \\strong{two| three}", "a \\strong{|one two| three}"},
    {"strong on", "Alpha |βeta|.", "Alpha \\strong{|βeta|}."},
    {"strong off", "\\strong{Alpha |βeta|.}", "\\strong{Alpha }|βeta|\\strong{.}"},
    /* Another command round the words or among them. */
    {"emph on", "\\strong{|Lit|ryn}", "\\strong{\\emph{|Lit|}ryn}"},
    {"emph off", "\\strong{\\emph{|Lit|}ryn}", "\\strong{|Lit|ryn}"},
    {"strong off", "\\emph{\\strong{H|ell|o}}", "\\emph{\\strong{H}|ell|\\strong{o}}"},
    {"strong off", "\\strong{\\emph{H|ell|o}}",
     "\\strong{\\emph{H}}\\emph{|ell|}\\strong{\\emph{o}}"},
    {"strong off", "\\strong{A\\emph{H|ell|o}B}",
     "\\strong{A\\emph{H}}\\emph{|ell|}\\strong{\\emph{o}B}"},
    {"strong off", "\\strong{\\strong{H|ell|o}}",
     "\\strong{\\strong{H}}|ell|\\strong{\\strong{o}}"},
    {"strong on", "|One \\emph{two} three|", "\\strong{|One \\emph{two} three|}"},
    {"strong on", "One \\emph{t|wo} thr|ee", "One \\emph{t}\\strong{\\emph{|wo} thr|}ee"},
    {"strong off", "\\strong{One \\emph{t|wo} thr|ee}",
     "\\strong{One \\emph{t}}\\emph{|wo} thr|\\strong{ee}"},
    {"strike off", "|a\\strike{b}\\emph{\\strike{c}}d|", "|ab\\emph{c}d|"},
    /* Spaces, atoms, escapes and line endings. */
    {"emph on", "a| |b", "a\\emph{| |}b"},
    {"strong on", "a|\\space()|b", "a\\strong{|\\space()|}b"},
    {"strong on", "a|\\*|b", "a\\strong{|\\*|}b"},
    {"emph on", "a|\\space()b\\*|c", "a\\emph{|\\space()b\\*|}c"},
    {"strong on", "a|\r\n  b|c", "a|\r\n  \\strong{b|}c"},
    {"strong on", "|Hell|o\\newline()Tail", "\\strong{|Hell|}o\\newline()Tail"},
    {"strong on", "He|llo\\newline()Ta|il", "He\\strong{|llo\\newline()Ta|}il"},
    {"strong on", "He|llo\nTa|il", "He\\strong{|llo\nTa|}il"},
    {"strong off", "a \\strong{| b|}", "a | b|"},
    /* A command name that a wrapper parted from the text after it is closed. */
    {"strong off", "a\\space\\strong{|word|}", "a\\space()|word|"},
    {"strong off", "a\\newline\\strong{|word|}", "a\\newline()|word|"},
    {"emph off", "a\\space\\emph{|word|}", "a\\space()|word|"},
    {"strong off", "a\\space\\strong{\\strong{|word|}}", "a\\space()|word|"},
    {"strong off", "a\\strong{|\\space|}word", "a|\\space()|word"},
    {"strong off", "a\\strong{|word\\space|}b", "a|word\\space()|b"},
    {"strong off", "a\\space\\strong{|(word)|}", "a\\space()|(word)|"},
    {"strong off", "a\\space\\strong{|\n(word)|}", "a\\space|\n(word)|"},
    {"strong off", "a\\space \\strong{|(word)|}", "a\\space |(word)|"},
    {"strong off", "a\\space()\\strong{|word|}", "a\\space()|word|"},
    {"strong off", "a\\space(\n-- [keep]\n thin)\\strong{|word|}",
     "a\\space(\n-- [keep]\n thin)|word|"},
    {"strong off", "a\\strong{|word|}b", "a|word|b"},
    {"strong off", "a\\space.\\strong{|word|}", "a\\space().|word|"},
    {"strong off", "a\\tab\\strong{|[|}[b", "a\\tab|\\[|[b"},
    /* Hyphens and scripts that would read otherwise once a command between them goes. */
    {"strong off", "a-\\strong{|-|}b", "a-|-|b"},
    {"strong off", "-\\strong{|-|}b", "-|-|b"},
    {"strong off", "One\n-\\strong{|-|}b", "One\n-|-|b"},
    {"strong off", "One\n-\\strong{|-|} b", "One\n\\-|-| b"},
    {"strong off", "ko\\-\\strong{|-|}ne", "ko|-|ne"},
    /* One of the two hyphens that a backslash keeps text. */
    {"strong on", "a|\\-|-b", "a\\strong{|-|}-b"},
    {"strong on", "a\\-|-|b", "a-\\strong{|-|}b"},
    {"strong on", "|\\-|-", "\\strong{|-|}-"},
    {"strong on", "|a\\-|- b", "\\strong{|a-|}- b"},
    {"strong off", "a^\\strong{|\\{b\\}|}", "a^|\\{b\\}|"},
    /* Literal groups and braces beside the words. */
    {"strong on", "|A| [[B]]", "\\strong{|A|} [[B]]"},
    {"strong on", "|A|[[B]]", "\\strong{|A|}[[B]]"},
    {"strong on", "|A|[B]", "\\strong{|A|}[B]"},
    {"strong on", "|A|(B)", "\\strong{|A|}(B)"},
    {"strong on", "|A|\\{B\\}", "\\strong{|A|}\\{B\\}"},
    /* Comments stay lines of their own. */
    {"strong off", "\\strong{|hell|o\n-- comment\n}", "|hell|\\strong{o\n-- comment\n}"},
    {"strong off", "\\strong{|hello|\n-- comment\n}", "|hello|\n-- comment\n"},
    {"strong on", "|one\n-- comment\ntwo| three", "\\strong{|one\n-- comment\ntwo|} three"},
    {"strong on", "o|ne|\n-- comment\ntwo", "o\\strong{|ne|}\n-- comment\ntwo"},
    {"strong on", "one\n-- comment\n|two| three", "one\n-- comment\n\\strong{|two|} three"},
    {"strong on", "|One|\n-- after", "\\strong{|One|}\n-- after"},
    {"strong on", "|one \n-- comment\n|two", "\\strong{|one} \n-- comment\n|two"},
    {"strong on", "one| \n-- comment\n|two", "one\\strong{| \n-- comment\n|}two"},
    {"strong on", "|one \n-- comment\n\\strong{tw|o}", "\\strong{|one \n-- comment\ntw|o}"},
    {"strong off", "\\strong{|one|\n-- comment\ntwo}", "|one|\n-- comment\n\\strong{two}"},
    {"strong on", "|one|\n-- comment\n\\strong{two}", "\\strong{|one|\n-- comment\ntwo}"},
    /* A line ending is a space no command written starts or ends at; so is a \\newline with the
     * spaces beside it. */
    {"strong on", "a |word\n|b", "a \\strong{|word}\n|b"},
    {"strong on", "a|\n|b", "a\\strong{|\n|}b"},
    {"strong off", "\\strong{|one\n|two}", "|one\n|\\strong{two}"},
    {"strong off", "\\strong{one\n|two|\nthree}", "\\strong{one}\n|two|\n\\strong{three}"},
    {"strong on", "\\strong{one}\n|two|\n\\strong{three}", "\\strong{one\n|two|\nthree}"},
    {"font-size 20pt", "\\strong{one\n}|two|", "\\strong{one\n}\\format(font-size: 20pt){|two|}"},
    {"strong off", "\\strong{|one| \\newline  two}", "|one| \\newline  \\strong{two}"},
    {"strong on", "|one| \\newline  \\strong{two}", "\\strong{|one| \\newline  two}"},
    {"strong on", "one| \\newline  |two", NULL},
    {"strong on", "|one| \\tab  two", "\\strong{|one|} \\tab  two"},
    {"strong on", "|one \\tab|  two", "\\strong{|one \\tab|}  two"},
    {"strong off", "\\strong{one \\space(en) |two|}", "\\strong{one \\space(en)} |two|"},
    /* A formula shows a line through it, but is as bold as it is written. */
    {"strike on", "one |\\(a + b\\)| two", "one \\strike{|\\(a + b\\)|} two"},
    {"strike off", "\\strike{one |\\(a + b\\)| two}", "\\strike{one }|\\(a + b\\)|\\strike{ two}"},
    {"strong on", "|one \\(a + b\\)| two", "\\strong{|one }\\(a + b\\)| two"},
    {"strong on", "one |\\(a + b\\)| two", NULL},
    /* An object the selection ends at stands in a command only with words on both sides. */
    {"strong off", "\\strong{|one|\\rectangle(width: 1in, height: 1in)two}",
     "|one|\\rectangle(width: 1in, height: 1in)\\strong{two}"},
    /* Several paragraphs, with each line ending. */
    {"strong on", "a |word\n\nmore| b", "a \\strong{|word}\n\n\\strong{more|} b"},
    {"strong on", "a |word\r\n\r\nmore| b", "a \\strong{|word}\r\n\r\n\\strong{more|} b"},
    {"strong off", "\\strong{a |word}\n\n\\strong{more| b}",
     "\\strong{a }|word\n\nmore|\\strong{ b}"},
    {"font-size 20pt", "|One\n\nTwo|\n\nThree", "\\block(font-size: 20pt){|One\n\nTwo|}\n\nThree"},
    {"font-size 20pt", "|One\r\n\r\nTwo|\r\n\r\nThree",
     "\\block(font-size: 20pt){|One\r\n\r\nTwo|}\r\n\r\nThree"},
    {"font-size 20pt", "|One\r\rTwo|\r\rThree", "\\block(font-size: 20pt){|One\r\rTwo|}\r\rThree"},
    {"font-size", "\\block(font-size: 20pt){|One\n\nTwo|}\n\nThree", "|One\n\nTwo|\n\nThree"},
    {"font-size", "\\block(font-size: 20pt){|One|\n\nTwo}\n\nThree",
     "|One|\n\n\\block(font-size: 20pt){Two}\n\nThree"},
    {"strong on", "a\\strong{|b}\\emph{c}d|", "a\\strong{|b\\emph{c}d|}"},
    {"strong off", "\\strong{|a\\emph{b}\\strong{c}d|}", "|a\\emph{b}cd|"},
    {"strong off", "\\strong{|a}\\strong{b}\\emph{\\strong{c}}d|", "|ab\\emph{c}d|"},
    /* Options: set, set again, joined, nested, parted, emptied. */
    {"font-size 20pt", "One |two| three", "One \\format(font-size: 20pt){|two|} three"},
    {"font-size 18pt", "One \\format(font-size: 20pt){|two|} three",
     "One \\format(font-size: 18pt){|two|} three"},
    {"color red", "One \\format(font-size: 20pt){|two|} three",
     "One \\format(font-size: 20pt, color: red){|two|} three"},
    {"color red", "One |two| three", "One \\color(red){|two|} three"},
    {"font-size 20pt", "One \\color(red){|two|} three",
     "One \\format(color: red, font-size: 20pt){|two|} three"},
    {"font-size", "One \\format(color: red, font-size: 20pt){|two|} three",
     "One \\color(red){|two|} three"},
    {"font-size", "One \\format(font-size: 20pt){|two|} three", "One |two| three"},
    {"font-size 12pt", "\\format(font-size: 20pt){one |two| three}",
     "\\format(font-size: 20pt){one \\format(font-size: 12pt){|two|} three}"},
    {"font-size", "\\format(font-size: 20pt){one |two| three}",
     "\\format(font-size: 20pt){one }|two|\\format(font-size: 20pt){ three}"},
    {"font-size", "\\format(font-size: 20pt, color: red){one |two| three}",
     "\\format(font-size: 20pt, color: red){one }\\color(red){|two|}\\format(font-size: 20pt, "
     "color: red){ three}"},
    {"font-size 20pt", "|One \\format(font-size: 12pt){two} three|",
     "\\format(font-size: 20pt){|One two three|}"},
    {"font-size 20pt", "|One \\format(font-size: 12pt, color: red){two} three|",
     "\\format(font-size: 20pt){|One \\color(red){two} three|}"},
    {"font-size 20pt", "One \\emph{t|wo} thr|ee",
     "One \\emph{t}\\format(font-size: 20pt){\\emph{|wo} thr|}ee"},
    {"font-size 20pt", "\\strong{|One|}", "\\strong{\\format(font-size: 20pt){|One|}}"},
    {"strong on", "\\format(font-size: 20pt){|One|}", "\\strong{\\format(font-size: 20pt){|One|}}"},
    {"underline true", "One |two| three", "One \\underline{|two|} three"},
    {"font-size 20pt", "One \\underline{|two|} three",
     "One \\format(underline: true, font-size: 20pt){|two|} three"},
    {"font-size", "One \\format(underline: true, font-size: 20pt){|two|} three",
     "One \\underline{|two|} three"},
    {"underline false", "One \\underline{|two|} three", "One |two| three"},
    {"underline false", "One \\underline{two |three|}", "One \\underline{two }|three|"},
    {"style small", "One |two| three", "One \\format(small){|two|} three"},
    {"style small", "One \\format(font-size: 20pt){|two|} three",
     "One \\format(small, font-size: 20pt){|two|} three"},
    {"style large", "One \\format(small, color: red){|two|} three",
     "One \\format(large, color: red){|two|} three"},
    /* One written by its name keeps it where it stands, and the options beside it change. */
    {"style large", "One \\format(color: red, style: small){|two|} three",
     "One \\format(color: red, style: large){|two|} three"},
    {"font-size 20pt", "One \\format(font-size: 9pt, style: small){|two|} three",
     "One \\format(font-size: 20pt, style: small){|two|} three"},
    {"color", "One \\format(color: red, style: small){|two|} three",
     "One \\format(style: small){|two|} three"},
    {"color red", "One \\format(small){|two|} three",
     "One \\format(small, color: red){|two|} three"},
    /* Words at the selection's edge that show the value stay in the command the edge would part. */
    {"strong on", "|ab \\format(font-weight: 700){cd| ef} gh",
     "\\strong{|ab }\\format(font-weight: 700){cd| ef} gh"},
    {"font-size 20pt", "|ab \\format(font-size: 20pt, color: red){cd| ef} gh",
     "\\format(font-size: 20pt){|ab }\\format(font-size: 20pt, color: red){cd| ef} gh"},
    {"font-size 20pt", "\\format(font-size: 20pt, color: red){ab |cd} ef| gh",
     "\\format(font-size: 20pt, color: red){ab |cd}\\format(font-size: 20pt){ ef|} gh"},
    {"font-size 20pt",
     "\\format(font-size: 20pt, color: red){ab |cd}\\emph{ ef} \\format(font-size: 20pt, tracking: "
     "1pt){gh| ij}",
     "\\format(font-size: 20pt, color: red){ab |cd}\\format(font-size: 20pt){\\emph{ ef} "
     "}\\format(font-size: 20pt, tracking: 1pt){gh| ij}"},
    {"strong on", "|ab \\strong{cd| ef} gh", "\\strong{|ab cd| ef} gh"},
    {"font-size 18pt", "|ab \\format(font-size: 20pt, color: red){cd| ef} gh",
     "\\format(font-size: 18pt){|ab \\color(red){cd|}}\\format(font-size: 20pt, color: red){ ef} "
     "gh"},
    /* A list written over lines, a comment in it, one written close. */
    {"font-size 18pt", "\\format(\n  color: red,\n  font-size: 20pt,\n){|One|}",
     "\\format(\n  color: red,\n  font-size: 18pt,\n){|One|}"},
    {"tracking 1pt", "\\format(\n  color: red,\n  font-size: 20pt,\n){|One|}",
     "\\format(\n  color: red,\n  font-size: 20pt,\n  tracking: 1pt,\n){|One|}"},
    {"color", "\\format(\n  color: red,\n  font-size: 20pt,\n){|One|}",
     "\\format(\n  font-size: 20pt,\n){|One|}"},
    {"tracking 1pt", "\\format(color:red,font-size:20pt){|One|}",
     "\\format(color:red,font-size:20pt,tracking:1pt){|One|}"},
    {"tracking 1pt", "\\format(color: red, -- why\n  font-size: 20pt){|One|}",
     "\\format(color: red, -- why\n  font-size: 20pt,\n  tracking: 1pt){|One|}"},
    {"font-size 18pt", "\\format(color: red, -- why\n  font-size: 20pt){|One|}",
     "\\format(color: red, -- why\n  font-size: 18pt){|One|}"},
    {"color blue", "\\format(color: red, -- why\n  font-size: 20pt){|One|}",
     "\\format(color: blue, -- why\n  font-size: 20pt){|One|}"},
    /* A comment in an opening: a value changes in place, and what would take the comment along
       stays. */
    {"font-size 20pt", "\\format(font-size: 14pt -- why\n){|One|}",
     "\\format(font-size: 20pt -- why\n){|One|}"},
    {"font-size 12pt", "\\format(font-size: 14pt -- why\n){|One|}",
     "\\format(font-size: 12pt -- why\n){|One|}"},
    {"font-size", "\\format(font-size: 14pt -- why\n){|One|}", NULL},
    {"font-size", "\\format(font-size: 14pt, color: red -- why\n){|One|}",
     "\\format(color: red -- why\n){|One|}"},
    {"font-size", "\\format(font-size: 14pt, -- why\n color: red){|One|}", NULL},
    {"font-size", "\\format(font-size: 14pt -- why\n){One |two| three}",
     "\\format(font-size: 14pt -- why\n){One }|two|\\format(font-size: 14pt){ three}"},
    {"font-size", "|One \\format(font-size: 14pt -- why\n){two} \\format(font-size: 14pt){three}|",
     "|One \\format(font-size: 14pt -- why\n){two} three|"},
    {"font-size 20pt", "|One \\format(font-size: 14pt, -- why\n color: red){two} three|",
     "\\format(font-size: 20pt){|One \\format(font-size: 20pt, -- why\n color: red){two} three|}"},
    {"font-size 20pt", "\\format(font-size: 20pt){One }\\format(font-size: 14pt -- why\n){|two|}",
     "\\format(font-size: 20pt){One }\\format(font-size: 20pt -- why\n){|two|}"},
    {"color blue", "|One \\color(red -- why\n){two} three|",
     "\\color(blue){|One \\color(red -- why\n){\\color(blue){two}} three|}"},
    {"color", "|One \\color(red -- why\n){two} three|", NULL},
    {"font-size 12pt", "\\block(font-size: 14pt -- why\n){|One\n\nTwo|}",
     "\\block(font-size: 12pt -- why\n){|One\n\nTwo|}"},
    {"strong off", "\\format(font-weight: 700 -- why\n){|One|}",
     "\\format(font-weight: 400 -- why\n){|One|}"},
    {"strike off", "\\strike(\n-- why\n){One |two|}", "\\strike(\n-- why\n){One }|two|"},
    {"strike off", "|One \\strike(\n-- why\n){two}|",
     "|One \\strike(\n-- why\n){\\format(strike: false){two|}}"},
    {"underline false", "|One \\underline(\n-- why\n){two}|",
     "|One \\underline(\n-- why\n){\\format(underline: false){two|}}"},
    /* Commands that hold their text whole, code, scripts. */
    {"strong on", "a \\link(\"https://x.example\"){b|c|d}",
     "a \\link(\"https://x.example\"){b\\strong{|c|}d}"},
    {"strong off", "\\strong{a \\link(\"https://x.example\"){b|c|d}}",
     "\\strong{a \\link(\"https://x.example\"){b\\format(font-weight: 400){|c|}d}}"},
    {"strong off", "\\strong{a\\nobreak{b|c|d}e}",
     "\\strong{a\\nobreak{b\\format(font-weight: 400){|c|}d}e}"},
    {"strong on", "\\verb{ab|cd|ef}", "\\verb{ab}\\strong{\\verb{|cd|}}\\verb{ef}"},
    {"strong off", "\\strong{\\verb{ab|cd|ef}}",
     "\\strong{\\verb{ab}}\\verb{|cd|}\\strong{\\verb{ef}}"},
    {"strong off", "\\strong{\\verb[[ab|cd|ef]]}",
     "\\strong{\\verb[[ab]]}\\verb[[|cd|]]\\strong{\\verb[[ef]]}"},
    {"strong off", "\\verb{ab}\\strong{\\verb{|cd|}}\\verb{ef}", "\\verb{ab|cd|ef}"},
    {"strong on", "\\verb{a{b|c}d|e}", "\\strong{\\verb{a{b|c}d|e}}"},
    /* A link goes round the words, one in each paragraph, outside what is round them alone. */
    {"link intro", "One |two| three", "One \\link(intro){|two|} three"},
    {"link \"https://x.example/a?b=1\"", "|One|", "\\link(\"https://x.example/a?b=1\"){|One|}"},
    {"link intro", "\\strong{|One|}", "\\link(intro){\\strong{|One|}}"},
    {"link intro", "\\strong{One |two| three}", "\\strong{One \\link(intro){|two|} three}"},
    {"link intro", "O|ne \\emph{tw|o} three", "O\\link(intro){|ne \\emph{tw|}}\\emph{o} three"},
    {"link intro", "a |word\n\nmore| b", "a \\link(intro){|word}\n\n\\link(intro){more|} b"},
    {"link intro", "|One\n\n\\heading{Two}|",
     "\\link(intro){|One}\n\n\\heading{\\link(intro){Two|}}"},
    {"link intro", "a|\r\n  b|c", "a|\r\n  \\link(intro){b|}c"},
    {"link intro", "one |\\(a + b\\)| two", "one \\link(intro){|\\(a + b\\)|} two"},
    {"link intro", "\\verb{ab|cd|ef}", "\\verb{ab}\\link(intro){\\verb{|cd|}}\\verb{ef}"},
    {"link intro", "\\strong{a\\nobreak{b|c|d}e}", "\\strong{a\\nobreak{b\\link(intro){|c|}d}e}"},
    {"link intro", "|a \\nobreak{b| c}", "\\link(intro){|a }\\nobreak{\\link(intro){b|} c}"},
    /* An object of the line is linked as a word is, and one beside the words is not. */
    {"link intro", "one |\\rectangle(width: 1in, height: 1in)| two",
     "one \\link(intro){|\\rectangle(width: 1in, height: 1in)|} two"},
    {"link intro", "|\\rectangle(width: 1in, height: 1in) one| two",
     "\\link(intro){|\\rectangle(width: 1in, height: 1in) one|} two"},
    {"link intro", "\\strong{\\rectangle(width: 1in, height: 1in)|one|}",
     "\\strong{\\rectangle(width: 1in, height: 1in)\\link(intro){|one|}}"},
    /* One the selection reaches, or a caret stands in, is changed whole: its target in place. */
    {"link other", "One \\link(intro){t|w|o} three", "One \\link(other){t|w|o} three"},
    {"link other", "One \\link(intro){t||wo} three", "One \\link(other){t||wo} three"},
    {"link other", "\\link(intro){||two}", "\\link(other){||two}"},
    {"link other", "\\link(intro){\\strong{two||}} three", "\\link(other){\\strong{two||}} three"},
    {"link other", "One|| \\link(intro){two}", NULL},
    {"link other", "\\link(color: red, target: \"a, b\"){|two|}",
     "\\link(color: red, target: other){|two|}"},
    {"link other", "\\link( intro ,color:red)[[t|w|o]]", "\\link( other ,color:red)[[t|w|o]]"},
    {"link other", "\\link(intro -- why\n){|two|}", "\\link(other -- why\n){|two|}"},
    {"link other", "\\link(intro){a \\strong(x: true){b} |c|} d",
     "\\link(other){a \\strong(x: true){b} |c|} d"},
    {"link other", "\\link(intro){two\\rectangle(width: 1in, height: 1in)}| three|",
     "\\link(intro){two\\rectangle(width: 1in, height: 1in)}\\link(other){| three|}"},
    /* With more than its words selected one link holds them all. */
    {"link other", "One |two \\link(intro){th|ree} four", "One \\link(other){|two th|ree} four"},
    {"link other", "|One \\link(a){two} three \\link(b, color: red){four}| five",
     "\\link(other){|One two three \\color(red){four|}} five"},
    /* It comes off its words, which keep its other options. */
    {"unlink", "One \\link(intro){t|w|o} three", "One t|w|o three"},
    {"unlink", "One \\link(intro){t||wo} three", "One t||wo three"},
    {"unlink", "One \\link(intro){two||} three", "One two|| three"},
    {"unlink", "One |two| three", "One |two| three"},
    {"unlink", "One \\link(intro){two}| three|", "One \\link(intro){two}| three|"},
    {"unlink", "One \\link(intro, color: red){t|w|o} three", "One \\color(red){t|w|o} three"},
    {"unlink", "\\link(color: red, target: intro, style: small){|two|}",
     "\\format(small, color: red){|two|}"},
    {"unlink", "\\strong{a }\\link(intro){\\strong{|b|}}\\strong{ c}", "\\strong{a |b| c}"},
    {"unlink", "|a \\link(x){b}\n\nc \\link(y){d} e|", "|a b\n\nc d e|"},
    {"unlink", "a\\tab\\link(intro){|b|}", "a\\tab()|b|"},
    {"unlink", "\\link(intro){a \\strong(x: true){b} |c|} d", "a \\strong(x: true){b} |c| d"},
    {"unlink", "\\link(intro){\\rectangle(width: 1in, height: 1in)|two|}",
     "\\rectangle(width: 1in, height: 1in)|two|"},
    {"unlink", "\\link(intro -- why\n){|two|}", NULL},
    {"unlink", "\\link(intro, color: red -- why\n){|two|}", NULL},
    {"link intro", "\\verbatim{a |word|}", NULL},
    {"link intro", "|\\blankline|", NULL},
    {"superscript on", "x|2|y", "x^{|2|}y"},
    {"superscript off", "x^{|2|}y", "x|2|y"},
    {"subscript on", "x^{|2|}y", "x_{|2|}y"},
    {"subscript on", "x^{a|2|b}y", "x^{a}_{|2|}^{b}y"},
    {"superscript on", "x|2 \\strong{3}|y", "x^{|2 \\strong{3|}}y"},
    /* Bodies. */
    {"strong on", "\\heading{A |word|}", "\\heading{A \\strong{|word|}}"},
    {"strong on", "|One\n\n\\heading{Two}\n\nThree|",
     "\\strong{|One}\n\n\\heading{\\strong{Two}}\n\n\\strong{Three|}"},
    {"font-size 20pt", "\\list{\n  \\item{|One|}\n  \\item{Two}\n}",
     "\\list{\n  \\item{\\format(font-size: 20pt){|One|}}\n  \\item{Two}\n}"},
    {"font-size 20pt", "|One\n\n\\list{\n  \\item{Two}\n}|",
     "\\block(font-size: 20pt){|One\n\n\\list{\n  \\item{Two|}\n}}"},
    {"strong on", "\\table(columns: (1fr, 1fr)){\n  \\row{a \\cell{|b|}}\n}",
     "\\table(columns: (1fr, 1fr)){\n  \\row{a \\cell{\\strong{|b|}}}\n}"},
    /* A bar of a cell's text parts no cells where the command round it goes. */
    {"strong off", "\\table{\\row{\\strong{|a ¦ b|} ¦ c}}", "\\table{\\row{|a \\¦ b| ¦ c}}"},
    {"strong off", "\\table{\\row{\\strong{a |¦ b|} ¦ c}}",
     "\\table{\\row{\\strong{a }|\\¦ b| ¦ c}}"},
    {"strong off", "\\table{\\row{\\strong{|a \\\\¦\\¦ b|} ¦ c}}",
     "\\table{\\row{|a \\\\\\¦\\¦ b| ¦ c}}"},
    {"strong off", "\\table{\\row{\\strong{\\emph{|a ¦ b|}} ¦ c}}",
     "\\table{\\row{\\emph{|a ¦ b|} ¦ c}}"},
    {"strong off", "\\table{\\row{\\cell{\\strong{|a ¦ b|}} ¦ c}}",
     "\\table{\\row{\\cell{|a ¦ b|} ¦ c}}"},
    {"unlink", "\\table{\\row{\\link(u){a ||¦ b} ¦ c}}", "\\table{\\row{a ||\\¦ b ¦ c}}"},
    {"unlink", "\\table{\\row{\\link(u){a ¦|| b} ¦ c}}", "\\table{\\row{a \\¦|| b ¦ c}}"},
    {"unlink", "a\n\\link(u){||-- b}", "a\n||\\-- b"},
    {"unlink", "\\link(u){a\\tab||}s", "a\\tab()||s"},
    /* What no change is written into. */
    {"strong off", "a\\space\\strong(\n-- [keep]\n ){|word|}",
     "a\\space\\strong(\n-- [keep]\n ){\\format(font-weight: 400){|word|}}"},
    {"strong off", "\\strong\n-- [keep]\n{|word|}", "\\strong\n-- [keep]\n{|word|}"},
    {"strong off", "\\strong(x: true){|word|}", NULL},
    {"strong on", "\\strong(x: true){|word|}", NULL},
    {"strong on", "|A|{B}", "\\strong{|A|}{B}"},
    {"strong off", "a\\strong{|\\space|}{tail}", NULL},
    {"strong off", "a\\strong{|\\space|}\n {tail}", NULL},
    {"strong off", "\\pair{\\strong{|A|}}{B}", "\\pair{|A|}{B}"},
    {"strong off", "\\pair{\\strong{|A|}}", "\\pair{|A|}"},
    {"strong on", "\\verbatim{a |word|}", NULL},
    {"strong on", "|\\blankline|", NULL},
    /* Deep. */
    {"strong off",
     "\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{"
     "\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{H|"
     "ell|o}}}}}}}}}}}}}}}}}}}}",
     "\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{"
     "\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{H}}"
     "}}}}}}}}}}}}}}}}}}|ell|\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{"
     "\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{"
     "\\strong{\\strong{\\strong{o}}}}}}}}}}}}}}}}}}}}"},
};

/* Every allocation of the row's change failing in turn leaves the source and no memory. */
static bool change_fails(const document *d, const marked_text *before,
                         const litryn_format_change *change)
{
    bool failed = true;
    for (size_t attempt = 1; failed; ++attempt)
    {
        test_allocator_state memory = {.fail_on_attempt = attempt};
        change_result c;
        const litryn_result r = change_of(test_allocator_make(&memory), d, before->start,
                                          before->end, change, false, &c);
        failed = r != LITRYN_OK;
        CHECK(!failed || r == LITRYN_ERROR_OUT_OF_MEMORY);
        change_release(&c);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

/* A row writes its words, and nothing when it is asked again on the selection it left; `apart`, its
 * source is a piece to each byte. */
static bool row_holds(const format_row *row, bool apart, bool compact)
{
    const marked_text before = marked(row->before);
    const marked_text after = marked(row->after ? row->after : row->before);
    const litryn_format_change change = asked_change(row->asked);
    document d;
    CHECK(document_open(&d, before.bytes, before.length, apart));
    CHECK(apart || change_fails(&d, &before, &change));
    change_result c;
    CHECK(change_of(litryn_allocator_system(), &d, before.start, before.end, &change, compact,
                    &c) == LITRYN_OK);
    if (c.made != (row->after != NULL))
    {
        fprintf(stderr, "%s: %s\n  %s\n", row->asked, row->before,
                c.made ? "is written" : "is refused");
    }
    CHECK(c.made == (row->after != NULL));
    const bool writes = row->after && strcmp(row->before, row->after) != 0;
    if (writes)
    {
        CHECK(litryn_source_apply(d.source, litryn_source_revision(d.source), c.edits.data,
                                  c.edits.length) == LITRYN_OK);
    }
    CHECK(source_is(d.source, &after, row->asked));
    CHECK(writes == (c.edits.length != 0));
    if (row->after && (c.selection[0] != after.start || c.selection[1] != after.end))
    {
        fprintf(stderr, "%s: %s\n  selects [%zu, %zu), want [%zu, %zu)\n", row->asked, row->after,
                c.selection[0], c.selection[1], after.start, after.end);
    }
    CHECK(!row->after || (c.selection[0] == after.start && c.selection[1] == after.end));
    change_release(&c);
    document_close(&d);
    if (!writes)
    {
        return true;
    }
    CHECK(document_open(&d, after.bytes, after.length, false));
    CHECK(change_of(litryn_allocator_system(), &d, after.start, after.end, &change, compact, &c) ==
          LITRYN_OK);
    CHECK(!c.edits.length);
    CHECK(!change.length || c.shown == c.asked);
    change_release(&c);
    document_close(&d);
    return true;
}

/* New options in a document that writes its lists close are written so; a list that stands keeps
 * its own form. */
static bool written_close(void)
{
    static const format_row rows[] = {
        {"font-size 20pt", "One \\color(red){|two|} three",
         "One \\format(color:red,font-size:20pt){|two|} three"},
        {"font-size 20pt", "|One\n\nTwo|", "\\block(font-size:20pt){|One\n\nTwo|}"},
        {"tracking 1pt", "One \\format(color: red, font-size: 20pt){|two|} three",
         "One \\format(color: red, font-size: 20pt, tracking: 1pt){|two|} three"},
    };

    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        CHECK(row_holds(&rows[i], false, true));
    }
    return true;
}

/* A text of `count` paragraphs: a word in its middle is changed by reading what stands near it,
 * however long the text; all of it takes a mark in each paragraph, which comes off again, and a
 * size by one command round them. *near is what the word's change read. */
static bool long_text(size_t count, size_t *near)
{
    static const char prefix[] = PREFIX, suffix[] = SUFFIX, words[] = "One two three",
                      opening[] = "\\strong{";
    const size_t line = sizeof(words) - 1 + 2, head = sizeof(prefix) - 1;
    const size_t length = head + count * line - 2 + sizeof(suffix) - 1;
    const size_t marked_line = line + sizeof(opening) - 1 + 1;
    const size_t marked_length = length + count * (marked_line - line);
    char *const plain = malloc(length), *const strong = malloc(marked_length),
                *const got = malloc(marked_length);
    CHECK(plain && strong && got);
    memcpy(plain, prefix, head);
    memcpy(strong, prefix, head);
    for (size_t i = 0; i < count; ++i)
    {
        const size_t tail = i + 1 < count ? 2 : 0;
        char *at = plain + head + i * line;
        memcpy(at, words, sizeof(words) - 1);
        memcpy(at + sizeof(words) - 1, "\n\n", tail);
        at = strong + head + i * marked_line;
        memcpy(at, opening, sizeof(opening) - 1);
        memcpy(at + sizeof(opening) - 1, words, sizeof(words) - 1);
        memcpy(at + marked_line - 3, "}\n\n", 1 + tail);
    }
    memcpy(plain + length - (sizeof(suffix) - 1), suffix, sizeof(suffix) - 1);
    memcpy(strong + marked_length - (sizeof(suffix) - 1), suffix, sizeof(suffix) - 1);

    const litryn_allocator allocator = litryn_allocator_system();
    const size_t end = length - (sizeof(suffix) - 1), middle = head + count / 2 * line + 4;
    const litryn_format_change size = asked_change("font-size 20pt"),
                               on = asked_change("strong on"), off = asked_change("strong off");
    document d;
    change_result c;
    CHECK(document_open(&d, plain, length, false));
    CHECK(change_of(allocator, &d, middle, middle + 3, &on, false, &c) == LITRYN_OK);
    CHECK(c.made && c.edits.length == 2);
    *near = c.read;
    change_release(&c);
    CHECK(change_of(allocator, &d, head, end, &size, false, &c) == LITRYN_OK);
    CHECK(c.made && c.edits.length == 2);
    change_release(&c);
    CHECK(change_of(allocator, &d, head, end, &on, false, &c) == LITRYN_OK);
    CHECK(c.made && c.edits.length == 2 * count);
    CHECK(litryn_source_apply(d.source, 1, c.edits.data, c.edits.length) == LITRYN_OK);
    CHECK(litryn_source_length(d.source) == marked_length &&
          litryn_source_copy(d.source, litryn_source_revision(d.source), 0, marked_length, got) ==
              LITRYN_OK &&
          !memcmp(got, strong, marked_length));
    const size_t selection[2] = {c.selection[0], c.selection[1]};
    change_release(&c);
    document_close(&d);

    CHECK(document_open(&d, strong, marked_length, false));
    CHECK(change_of(allocator, &d, selection[0], selection[1], &off, false, &c) == LITRYN_OK);
    CHECK(c.made && c.edits.length == 2 * count && c.selection[0] == head && c.selection[1] == end);
    CHECK(litryn_source_apply(d.source, 1, c.edits.data, c.edits.length) == LITRYN_OK);
    CHECK(litryn_source_length(d.source) == length &&
          litryn_source_copy(d.source, litryn_source_revision(d.source), 0, length, got) ==
              LITRYN_OK &&
          !memcmp(got, plain, length));
    change_release(&c);
    document_close(&d);
    free(got);
    free(strong);
    free(plain);
    return true;
}

int main(void)
{
    for (size_t i = 0; i < COUNT(format_rows); ++i)
    {
        CHECK(row_holds(&format_rows[i], false, false));
        CHECK(row_holds(&format_rows[i], true, false));
    }
    CHECK(written_close());
    size_t read[2];
    CHECK(long_text(256, &read[0]) && long_text(2048, &read[1]));
    CHECK(read[0] == read[1]);
    printf("%zu changes of selected text\n", COUNT(format_rows));
    return 0;
}
