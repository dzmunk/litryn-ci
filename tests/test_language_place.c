/* Where a caret stands (app/language_place.h), worked out by hand for each kind of place, in whole
 * texts and in texts that are being written; the bar in a text is the caret. */
#include "command_names.h"
#include "example_documents.h"
#include "language_document.h"
#include "language_place.h"
#include "platform.h"
#include "test.h"

#include <ctype.h>
#include <stdarg.h>

typedef struct expected
{
    const char *text, *place;
} expected;

/* `command head in paginate`, `option "fi" of rectangle in page`, `value of rectangle fill called`:
 * the spot, the name there in quotes, then what else is so. */
static const expected places[] = {
    /* A command's name. */
    {"\\|", "command called"},
    {"\\pag|", "command \"pag\" called"},
    {"\\p|age(a){x}", "command \"page\" called"},
    {"\\page|(a){x}", "command \"page\" called"},
    {"\\paginate(a){x \\|}", "command called in paginate"},
    {"\\paginate(a){x \\| y}", "command called in paginate"},
    {"\\paginate(a){x \\he|}", "command \"he\" called in paginate"},
    {"\\paginate(a){x \\stro|ng{y}}", "command \"strong\" called in paginate"},
    {"\\paginate(a){\\strong{x \\em|}}", "command \"em\" called in paginate strong"},
    {"\\paginate(a){\\strong{x \\em|", "command \"em\" called in paginate strong"},
    {"\\paginate(a){\\spa|ce(thin)}", "command \"space\" called in paginate"},
    {"\\paginate(a){\\newl|ine}", "command \"newline\" called in paginate"},
    {"\\lu|a{x}", "command \"lua\" called"},
    {"\\use(house, file: \"h.litryn\")\n\\house.ca|rd", "command \"house.card\" called"},
    {"\\house.|", "command \"house.\" called"},
    {"\\paginate(a){On \\page-|", "command \"page-\" called in paginate"},
    /* Nowhere. */
    {"|", "nowhere"},
    {"|\\page(a){x}", "nowhere"},
    {"\\page(a){x}|", "nowhere"},
    {"\\paginate(a){wo|rd}", "nowhere"},
    {"\\paginate(a){word|}", "nowhere"},
    {"\\paginate(a){word.|}", "nowhere"},
    {"\\paginate(a){well-|known}", "nowhere"},
    {"\\paginate(a){\\today.|}", "command \"today.\" called in paginate"},
    {"\\paginate(a){|}", "nowhere"},
    {"\\paginate(a){\\strong{x}| y}", "nowhere"},
    {"\\paginate(a){\\(x + \\al|pha\\)}", "nowhere"},
    {"\\paginate(a){\\verb{a \\he|ad}}", "nowhere"},
    {"\\lua{return \\he|ad}", "nowhere"},
    {"-- a \\com|ment\n\\page(a){}", "nowhere"},
    {"\\page(a, -- wid|th\n){}", "nowhere"},
    {"\\paginate(a){a \\\\|b}", "nowhere"},
    {"\\page|()", "command \"page\" called"},
    {"\\page()|", "nowhere"},
    {"\\page(width: 3in|)", "nowhere"},
    {"\\page(width: 3|in)", "nowhere"},
    /* An entry of an option list. */
    {"\\page(|", "option of page first"},
    {"\\page(|)", "option of page first"},
    {"\\page( |)", "option of page first"},
    {"\\page(|a, width: 3in){}", "option \"a\" of page first"},
    {"\\page(wi|)", "option \"wi\" of page first"},
    {"\\page(wi|", "option \"wi\" of page first"},
    {"\\page(a, column-|)", "option \"column-\" of page"},
    {"\\page(a, column-|, width: 3in)", "option \"column-\" of page"},
    {"\\page(a, |)", "option of page"},
    {"\\page(a,|", "option of page"},
    {"\\page(a, wi|dth: 3in)", "option \"width\" of page"},
    {"\\page(a, |width: 3in)", "option \"width\" of page"},
    {"\\page(a, width|: 3in)", "option \"width\" of page"},
    {"\\page(a, width: 3in, |)", "option of page"},
    {"\\page(a, width: 3in, he|", "option \"he\" of page"},
    {"\\page(a, -- a comment\n  |)", "option of page"},
    {"\\page(a, |, width: 3in)", "option of page"},
    {"\\paginate(a){\\strong(|){x}}", "option of strong first in paginate"},
    {"\\paginate(a){\\strong(co|", "option \"co\" of strong first in paginate"},
    {"\\paginate(a){\\space(|)}", "option of space first in paginate"},
    {"\\style(s, stroke: (|))", "option of style stroke"},
    {"\\style(s, stroke: (paint: red, wi|))", "option \"wi\" of style stroke"},
    {"\\style(s, stroke: (top: (|)))", "option of style stroke.top"},
    {"\\style(s, stroke: (|", "option of style stroke grouped"},
    {"\\style(s, stroke: (wi|))", "option \"wi\" of style stroke grouped"},
    {"\\style(s, stroke: (wi|", "option \"wi\" of style stroke grouped"},
    {"\\style(s, wrap: (wrap-|))", "option \"wrap-\" of style wrap grouped"},
    /* An option's value. */
    {"\\page(a, width:|)", "value of page width"},
    {"\\page(a, width: |)", "value of page width"},
    {"\\page(a, width: |", "value of page width"},
    {"\\page(a, width: |, height: 3in)", "value of page width"},
    {"\\page(a, size: a|", "value \"a\" of page size"},
    {"\\page(a, size: |a4)", "value \"a4\" of page size"},
    {"\\page(a, size: a|4){}", "value \"a4\" of page size"},
    {"\\style(s, stroke: (paint: |))", "value of style stroke.paint"},
    {"\\style(s, stroke: (paint: re|d, width: 1pt))", "value \"red\" of style stroke.paint"},
    {"\\style(s, tab-stops: [|])", "value of style tab-stops"},
    {"\\style(s, tab-stops: [1in, |])", "value of style tab-stops"},
    {"\\style(s, tab-stops: [(at: 1in, align: |)])", "value of style tab-stops.align"},
    {"\\style(s, tab-stops: [(|)])", "option of style tab-stops"},
    {"\\page(a, width: 2 * |)", "value of page width reckoned"},
    {"\\page(a, width: 2 * me|)", "value \"me\" of page width reckoned"},
    {"\\page(a, width: (2 + me|) * 3)", "value \"me\" of page width reckoned"},
    {"\\page(a, width: -|)", "value of page width reckoned"},
    {"\\page(a, width: 3in -|)", "value of page width reckoned"},
    {"\\page(a, width: me -|)", "value of page width reckoned"},
    {"\\page(a, width: me-|)", "value \"me-\" of page width"},
    {"\\page(a, width: 2 * me-|)", "value \"me-\" of page width reckoned"},
    {"\\page(a, width: house.me|)", "value \"house.me\" of page width"},
    {"\\page(a, width: house.|)", "value \"house.\" of page width"},
    {"\\page(a, width: house.|, height: 1in)", "value \"house.\" of page width"},
    {"\\page(a, width: 3.|)", "nowhere"},
    {"\\page(a, fill: \\house.|)", "value \"house.\" called of page fill"},
    {"\\page(a, bleed: no|ne)", "value \"none\" of page bleed"},
    {"\\style(s, hyphenate: tr|ue)", "value \"true\" of style hyphenate"},
    /* Within quotes. */
    {"\\style(s, font-family: \"|\")", "value quoted of style font-family"},
    {"\\style(s, font-family: \"Ti|\")", "value \"Ti\" quoted of style font-family"},
    {"\\style(s, font-family: \"Ti|", "value \"Ti\" quoted of style font-family"},
    {"\\style(s, font-family: \"|Tinos\", x: 1)", "value \"Tinos\" quoted of style font-family"},
    {"\\style(s, font-family: \"Tinos\"|)", "nowhere"},
    {"\\include(\"ch|\")", "value \"ch\" quoted of include file"},
    {"\\include(|)", "option of include first"},
    /* A command as a value. */
    {"\\page(a, fill: \\|)", "value called of page fill"},
    {"\\page(a, fill: \\ti|)", "value \"ti\" called of page fill"},
    {"\\page(a, fill: \\ti|nt(red, 50%))", "value \"tint\" called of page fill"},
    {"\\page(a, fill: \\tint(|))", "option of tint a value first"},
    {"\\page(a, fill: \\tint(re|, 50%))", "option \"re\" of tint a value first"},
    {"\\page(a, fill: \\tint(red, amount: |))", "value of tint amount a value"},
    {"\\style(for: \\he|)", "value \"he\" called of style for"},
    {"\\paginate(a){\\ref(\\hea|)}", "value \"hea\" called of ref target in paginate"},
    {"\\page(a, fill: \\linear-gradient([|]))", "value of linear-gradient stops a value"},
    {"\\page(a, fill: \\linear-gradient([red, (paint: |)]))",
     "value of linear-gradient stops.paint a value"},
    /* Bodies, one in another. */
    {"\\page(a){\\frame(x: 1in){\\list{\\item{x \\|}}}}", "command called in page frame list item"},
    {"\\page(a){\\frame(x: 1in){\\list{\\|", "command called in page frame list"},
    {"\\paginate(a){\\table{\\row{\\str|}}}", "command \"str\" called in paginate table row"},
    /* A text written as an option's value. */
    {"\\paginate(a, footer: {\\pa|}){x}", "command \"pa\" called in a value"},
    {"\\paginate(a, footer: (rest: {\\strong{\\|", "command called in a value strong"},
    {"\\paginate(a){\\table(x: {b \\e|}){}}", "command \"e\" called in paginate a value"},
};

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
static void add(litryn_spelling *text, const char *format, ...)
{
    char piece[256];
    va_list arguments;
    va_start(arguments, format);
    const int n = vsnprintf(piece, sizeof(piece), format, arguments);
    va_end(arguments);
    CHECK(n >= 0 && (size_t)n < sizeof(piece) && litryn_spelling_add(text, piece) == LITRYN_OK);
}

static void add_bytes(litryn_spelling *text, const char *whole, litryn_language_bytes bytes)
{
    CHECK(litryn_spelling_append(text, whole + bytes.start, bytes.length) == LITRYN_OK);
}

/* Says a place as `places` does. */
static void say_place(const char *text, const litryn_language_place *place, litryn_spelling *out)
{
    static const char *const spots[] = {"nowhere", "command", "option", "value"};
    add(out, "%s", spots[place->spot]);
    if (place->spot == LITRYN_LANGUAGE_NOWHERE)
    {
        return;
    }
    if (place->word.length)
    {
        add(out, " \"");
        add_bytes(out, text, place->word);
        add(out, "\"");
    }
    add(out, "%s%s", place->called ? " called" : "", place->quoted ? " quoted" : "");
    if (place->spot != LITRYN_LANGUAGE_COMMAND)
    {
        add(out, " of ");
        add_bytes(out, text, place->call.name);
        add(out, "%s%s", place->option.length ? " " : "", place->option.bytes);
        add(out, "%s%s", place->reckoned ? " reckoned" : "", place->valued ? " a value" : "");
    }
    if (place->spot == LITRYN_LANGUAGE_OPTION)
    {
        add(out, "%s%s", place->first ? " first" : "", place->grouped ? " grouped" : "");
    }
    const litryn_language_call *around = place->around.data;
    for (size_t i = 0; i < place->around.length; ++i)
    {
        add(out, "%s", i ? " " : " in ");
        add(out, "%s", around[i].name.length ? "" : "a value");
        add_bytes(out, text, around[i].name);
    }
}

static void test_places(void)
{
    const litryn_allocator allocator = litryn_allocator_system();
    size_t wrong = 0;
    for (size_t i = 0; i < sizeof(places) / sizeof(*places); ++i)
    {
        char text[256];
        const char *bar = strchr(places[i].text, '|');
        /* The first bar is the caret but where a table's text holds one. */
        const size_t at = (size_t)(bar - places[i].text);
        const size_t length = strlen(places[i].text) - 1;
        CHECK(bar && length < sizeof(text));
        memcpy(text, places[i].text, at);
        memcpy(text + at, bar + 1, length - at + 1);
        litryn_language_document d;
        CHECK(litryn_language_document_open(allocator, text, length, &d) == LITRYN_OK);
        litryn_language_place place;
        CHECK(litryn_language_place_at(allocator, d.source, d.syntax, at, &place) == LITRYN_OK);
        litryn_spelling said;
        litryn_spelling_init(&said, allocator);
        say_place(text, &place, &said);
        if (strcmp(said.bytes, places[i].place) != 0)
        {
            fprintf(stderr, "%s\n  expected %s\n  is       %s\n", places[i].text, places[i].place,
                    said.bytes);
            ++wrong;
        }
        litryn_spelling_destroy(&said);
        litryn_language_place_release(&place);
        litryn_language_document_close(&d);
    }
    CHECK(!wrong);
    printf("PASS %zu places read as worked out by hand\n", sizeof(places) / sizeof(*places));
}

/* The place at `at`, with the word up to there alone; `labelled` when a colon follows the whole. */
static bool place_before(const litryn_language_document *d, size_t at, litryn_language_place *out)
{
    CHECK(litryn_language_place_at(d->allocator, d->source, d->syntax, at, out) == LITRYN_OK);
    const size_t end = out->word.start + out->word.length;
    const litryn_language_call *around = out->around.data;
    CHECK(out->spot == LITRYN_LANGUAGE_NOWHERE || (out->word.start <= at && at <= end));
    for (size_t i = 0; i < out->around.length; ++i)
    {
        const litryn_language_bytes whole = around[i].whole;
        CHECK(whole.start < at && at < whole.start + whole.length + 1);
    }
    const bool labelled = litryn_language_labelled(d->source, out->word);
    out->word.length = out->word.start < at ? at - out->word.start : 0;
    return labelled;
}

/* Whether the place in the text that ends at `at` is the one in the whole, but for what no text cut
 * there tells: that a colon follows, that the value is a sum's first term, that a dash is a
 * number's or a backslash one of `\\(`. */
static bool same_cut(const litryn_language_document *whole, const char *path, const char *bytes,
                     size_t at)
{
    litryn_language_document part;
    litryn_language_place at_both[2];
    litryn_spelling said[2];
    CHECK(litryn_language_document_open(whole->allocator, bytes, at, &part) == LITRYN_OK);
    (void)place_before(&part, at, &at_both[0]);
    const bool labelled = place_before(whole, at, &at_both[1]);
    const bool sign = at && ((bytes[at - 1] == '-' && isdigit((unsigned char)bytes[at])) ||
                             (bytes[at - 1] == '\\' && bytes[at] == '('));
    at_both[1].reckoned = at_both[1].reckoned && at_both[0].reckoned;
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_language_place *place = at_both + i;
        place->first = place->first && !labelled;
        place->grouped = place->grouped && !labelled;
        litryn_spelling_init(&said[i], whole->allocator);
        say_place(bytes, place, &said[i]);
        litryn_language_place_release(place);
    }
    const bool same = sign || !strcmp(said[0].bytes, said[1].bytes);
    if (!same)
    {
        fprintf(stderr, "%s at %zu: %s\n  in the whole: %s\n", path, at, said[0].bytes,
                said[1].bytes);
    }
    litryn_spelling_destroy(&said[0]);
    litryn_spelling_destroy(&said[1]);
    litryn_language_document_close(&part);
    return same;
}

typedef struct tally
{
    size_t read, cut, wrong;
} tally;

static void cut_document(void *user, const char *path)
{
    tally *t = user;
    const litryn_allocator allocator = litryn_allocator_system();
    litryn_vector text;
    litryn_language_document whole;
    const size_t step = test_size_reduced() ? 1009 : 61;
    CHECK(litryn_platform_read_file(allocator, path, SIZE_MAX, &text, NULL) == LITRYN_OK);
    CHECK(litryn_vector_append(&text, "", 1) == LITRYN_OK);
    CHECK(litryn_language_document_open(allocator, text.data, text.length - 1, &whole) ==
          LITRYN_OK);
    for (size_t at = 0; at < text.length; ++at, ++t->read)
    {
        litryn_language_place place;
        (void)place_before(&whole, at, &place);
        litryn_language_place_release(&place);
        if (at % step == 0)
        {
            t->wrong += !same_cut(&whole, path, text.data, at);
            ++t->cut;
        }
    }
    litryn_language_document_close(&whole);
    litryn_vector_destroy(&text);
}

static void test_cut(void)
{
    tally t = {0};
    each_document(LITRYN_TEST_ROOT "/examples", cut_document, &t);
    CHECK(!t.wrong && t.cut);
    printf("PASS %zu places in the examples, %zu of them in the text cut there too\n", t.read,
           t.cut);
}

int main(void)
{
    test_places();
    test_cut();
    return 0;
}
