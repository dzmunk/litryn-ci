/* The numbered semantic index made from the last one (PUBLISHING "The semantic index by chunk"):
 * after each edit it is the index a build from nothing gives, it states every entry the edit
 * changed and no other, a failed build leaves nothing behind, and what it makes does not grow with
 * the text. */
#include "library.h"
#include "semantic_documents.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* An id's key gives what the id names, and nothing else here: no two ids of the text share one. */
static void ids_found(const litryn_semantic_index *x, const kept_entries *now)
{
    litryn_vector out;
    CHECK(litryn_vector_init(&out, litryn_allocator_system(), sizeof(litryn_semantic_entry *),
                             _Alignof(litryn_semantic_entry *)) == LITRYN_OK);
    for (size_t i = 0; i < now->count; ++i)
    {
        const char *label = now->of[i].label;
        if (!*label)
        {
            continue;
        }
        litryn_vector_clear(&out);
        CHECK(litryn_semantic_find_key(x, litryn_semantic_id_key(label), &out) == LITRYN_OK);
        const litryn_semantic_entry *const *found = out.data;
        CHECK(out.length == 1 && found[0] == litryn_semantic_find_label(x, label) &&
              found[0]->node.index == first_named(now, label)->entry.node.index);
    }
    litryn_vector_clear(&out);
    CHECK(litryn_semantic_find_key(x, litryn_semantic_id_key("nowhere"), &out) == LITRYN_OK &&
          !out.length);
    litryn_vector_destroy(&out);
}

/* The graph's index of `d`, made from its texts' chunks and so of a long block or list in parts,
 * lists what one that reads every text whole does. */
static void parts_list_the_whole(const document *d)
{
    const litryn_publishing *g = d->graph.result;
    const litryn_semantic_index *x = litryn_publishing_semantics(g);
    const litryn_semantic_request q = {
        .from = {.source = d->source, .id = ID, .authored = d->authored},
        .stories = x->stories.data,
        .count = x->stories.length,
        .names = {litryn_publishing_name_read, litryn_publishing_names_all, g},
        .elements = {litryn_publishing_element_declared, litryn_publishing_element_names, g}};
    litryn_semantic_index whole;
    CHECK(litryn_semantic_index_init(&whole, litryn_allocator_system()) == LITRYN_OK);
    CHECK(litryn_vector_append(&whole.styles, x->styles.data, x->styles.length) == LITRYN_OK);
    CHECK(litryn_semantic_index_build(&whole, &q) == LITRYN_OK);
    listing_equal(x, &whole);
    litryn_semantic_index_destroy(&whole);
}

/* The entries an edit's index made and those it states as changed, and the chunks of the text its
 * graph made. */
typedef struct taken
{
    size_t made, stated, chunks;
} taken;

/* Takes one edit: the graph derived from the last, and with `sweep` every allocation of that build
 * failing in turn. */
static taken take(document *d, const edit *e, bool sweep, size_t *failures)
{
    const litryn_allocator a = litryn_allocator_system();
    size_t root_child = 0;
    litryn_content_splice splice;
    CHECK(document_edit(d, e, &splice, &root_child) == 1);
    const litryn_semantic_index *before = litryn_publishing_semantics(d->graph.result);
    kept_entries was = entries_keep(before);
    litryn_publishing_derivation from = {.last = d->graph.result};
    for (size_t failure = 1; sweep; ++failure)
    {
        test_allocator_state memory = {.fail_on_attempt = failure};
        litryn_publishing_report r = {0};
        const litryn_result s =
            litryn_publishing_build_values(test_allocator_make(&memory), d->source, ID, d->authored,
                                           NULL, NULL, NULL, NULL, NULL, &from, &r);
        const bool failed = memory.attempts >= failure;
        CHECK(failed ? s == LITRYN_ERROR_OUT_OF_MEMORY && !r.result : s == LITRYN_OK && r.result);
        litryn_publishing_report_destroy(&r);
        CHECK(!memory.live_count && !memory.metadata_error);
        if (!failed)
        {
            break;
        }
        ++*failures;
    }
    litryn_publishing_report now = {0}, checked = {0}, cold = {0};
    CHECK(litryn_publishing_build_values(a, d->source, ID, d->authored, NULL, NULL, NULL, NULL,
                                         NULL, &from, &now) == LITRYN_OK &&
          now.result);
    from.verify = true;
    CHECK(litryn_publishing_build_values(a, d->source, ID, d->authored, NULL, NULL, NULL, NULL,
                                         NULL, &from, &checked) == LITRYN_OK &&
          checked.result);
    litryn_publishing_report_destroy(&checked);
    CHECK(litryn_publishing_build_values(a, d->source, ID, d->authored, NULL, NULL, NULL, NULL,
                                         NULL, NULL, &cold) == LITRYN_OK &&
          cold.result);
    /* The new index stands without the graph it was made from; only the last numbers are read. */
    const litryn_semantic_numbers *last = before->numbers;
    litryn_semantic_numbers_hold(last);
    litryn_publishing_report_destroy(&d->graph);
    d->graph = now;
    const litryn_semantic_index *x = litryn_publishing_semantics(now.result);
    const litryn_semantic_index *whole = litryn_publishing_semantics(cold.result);
    index_equal(x, whole);
    parts_list_the_whole(d);
    kept_entries is = entries_keep(x);
    read_same_told(last, &was, x, &is, true);
    read_same_told(last, &was, whole, &is, true);
    CHECK(litryn_semantic_numbers_read_same(whole->numbers, x->numbers, SIZE_MAX));
    litryn_publishing_report_destroy(&cold);
    litryn_semantic_changes changes;
    CHECK(litryn_semantic_changes_init(&changes, a) == LITRYN_OK);
    CHECK(litryn_semantic_changes_state(&changes, x, last, 1) == LITRYN_OK);
    changes_exact(&changes, &was, &is);
    ids_found(x, &is);
    const taken work = {
        .made = x->made, .stated = changes.changed.length, .chunks = now.text_items_made};
    litryn_semantic_changes_destroy(&changes);
    litryn_semantic_numbers_drop(last);
    entries_drop(&was);
    entries_drop(&is);
    return work;
}

#define PICTURE "\\rectangle(width: 1in, height: 1in, fill: black)"

static const char TEXT[] =
    "\\paginate{\\heading(first){One}\n\nPlain words.\n\n\\heading(inner, level: 2){Inside}\n\n"
    "A note\\footnote{Its body.} and an end\\endnote{Kept.} here.\n\n"
    "\\figure(pic){" PICTURE "\\caption{A picture}}\n\n"
    "\\list(kind: numbered){\\item{alpha}\\item(beta){beta}\\item{gamma}}\n\n"
    "See \\ref(second), \\ref(pic) and \\ref(beta).\n\n\\endnotes\n\n"
    "\\heading(second){Two}\n\nMore words\\footnote{Another.}.\n\n"
    "\\figure(last){" PICTURE "\\caption{The last}}\n\n\\heading(third){Three}\n\nThe end.}\n";

/* One after another over the same text, so each index is made from one made from another. */
static const edit EDITS[] = {
    {"a letter in prose", "Plain", 5, 0, "x"},
    {"a letter in a heading", "{One}", 4, 0, "s"},
    {"a paragraph split", "Plainx words", 6, 1, "\n\n"},
    {"a heading added first", "\\heading(first)", 0, 0, "\\heading(zero){None}\n\n"},
    {"a heading's level", "level: 2", 7, 1, "3"},
    {"a label renamed under its reference", "\\heading(second)", 9, 6, "other"},
    {"the reference renamed after it", "\\ref(second)", 5, 6, "other"},
    {"a label given twice", "\\heading(third)", 9, 5, "other"},
    {"one of them renamed back", "\\heading(other){Three}", 9, 5, "third"},
    {"an earlier entry given a later one's label", "\\heading(first)", 9, 5, "third"},
    {"it renamed back", "\\heading(third){Ones}", 9, 5, "first"},
    {"a letter in a footnote's body", "Its body", 3, 0, "x"},
    {"a footnote added before the others", "Plainx", 6, 0, "\\footnote{New.}"},
    {"a footnote taken away", "\\footnote{New.}", 0, WHOLE, ""},
    {"an endnote after its collector", "The end", 7, 0, "\\endnote{Lost.}"},
    {"a collector after it", "\\endnote{Lost.}.", 16, 0, "\n\n\\endnotes"},
    {"the first collector taken away", "\\endnotes\n\n\\heading", 0, 11, ""},
    {"an item added first", "\\item{alpha}", 0, 0, "\\item{new}"},
    {"the list made bulleted", "kind: numbered", 6, 8, "bulleted"},
    {"a list in its last item", "{gamma}", 6, 0, "\n\n\\list{\\item{one}\\item{two}}"},
    {"an item added before the others", "\\item{new}", 0, 0, "\\item{newer}"},
    {"the bulleted list numbered again", "kind: bulleted", 6, 8, "numbered"},
    {"an item added before those numbered", "\\item{newer}", 0, 0, "\\item{newest}"},
    {"it bulleted again", "kind: numbered", 6, 8, "bulleted"},
    {"a numbering given it", "kind: bulleted", 14, 0, ", numbering: roman"},
    {"an item taken from it", "\\item{newest}", 0, WHOLE, ""},
    {"no numbering given it", ", numbering: roman", 0, WHOLE, ""},
    {"a figure without its label", "\\figure(pic)", 7, 5, ""},
    {"a figure's caption", "{A picture}", 1, 1, "The"},
    {"the first figure taken away", "\\figure{" PICTURE "\\caption{The picture}}\n\n", 0, WHOLE,
     ""},
    {"a heading taken away", "\\heading(zero){None}\n\n", 0, WHOLE, ""},
    {"a title written", "Plain", 0, 0, "\\title{A book}\n\n"},
    {"a letter in it", "A book", 6, 0, "s"},
    {"its author", "\\title", 0, 0, "\\author{Ann}\n\n"},
    {"a letter in prose beside them", "Plain", 5, 0, "y"},
    {"another author", "\\author{Ann}\n\n", 0, 0, "\\author{Bo}\n\n"},
    {"the title taken away", "\\title{A books}\n\n", 0, WHOLE, ""},
};

/* `count` items, each saying `word` and its number and followed by `end`. */
static size_t items_written(char *to, size_t room, const char *word, size_t from, size_t count,
                            const char *end)
{
    size_t n = 0;
    for (size_t i = from; i < from + count; ++i)
    {
        n += (size_t)snprintf(to + n, room - n, "\\item{%s %02zu.}%s", word, i, end);
        CHECK(n < room);
    }
    return n;
}

/* A text whose lists, quote and block are long enough that what they hold is read in parts: a
 * numbered list with a list, notes, their collector and an id in its items, one in a block,
 * paragraphs in a quote, and a bulleted list, all of it one part, as its items are on one line. Its
 * title is as long, and one part. */
static void long_text(char *to, size_t room)
{
    size_t n = (size_t)snprintf(to, room,
                                "\\paginate{\\heading(first){One}\n\nBefore the list.\n\n"
                                "\\list(kind: numbered, start: 3){\n");
    n += items_written(to + n, room - n, "Entry", 1, 8, "\n");
    n += (size_t)snprintf(to + n, room - n,
                          "\\item(marked){Marked.\n\n\\list(kind: numbered){\\item{inner one}"
                          "\\item{inner two}}}\n\\item{Noted\\footnote{Its note.}.}\n"
                          "\\item{Kept\\endnote{Its end, as \\ref(first) says.}.}\n"
                          "\\item{Collected.\n\n\\endnotes}\n");
    n += items_written(to + n, room - n, "Entry", 13, 11, "\n");
    n +=
        (size_t)snprintf(to + n, room - n,
                         "}\n\n\\heading{Between}\n\n\\heading{Further}\n\nSee \\ref(marked).\n\n"
                         "\\block{\nOpening words.\n\n\\list(kind: numbered, numbering: roman){\n");
    n += items_written(to + n, room - n, "Roman", 1, 24, "\n");
    n += (size_t)snprintf(to + n, room - n,
                          "\\item(roman){The last of them.}\n}\n\nClosing "
                          "words\\footnote{A closing note.}.\n\n\\endnotes}\n\n\\title{");
    for (size_t i = 1; i <= 24; ++i)
    {
        n += (size_t)snprintf(to + n, room - n, "Word \\emph{%02zu} ", i);
        CHECK(n < room);
    }
    n += (size_t)snprintf(to + n, room - n, "}\n\n\\quote{");
    for (size_t i = 1; i <= 24; ++i)
    {
        n += (size_t)snprintf(to + n, room - n, "Quoted %02zu.\n\n", i);
        CHECK(n < room);
    }
    n += (size_t)snprintf(to + n, room - n, "\\heading(quoted){In a quote}}\n\n\\list{");
    n += items_written(to + n, room - n, "Bullet", 1, 24, "");
    n += (size_t)snprintf(to + n, room - n,
                          "}\n\nLast\\endnote{The last.}.\n\n\\endnotes\n\nThe end.}\n");
    CHECK(n < room);
}

/* An edit of that text, and how many of the index's entries it may make. */
typedef struct long_edit
{
    edit edit;
    size_t made;
} long_edit;

#define BULLET(n) "\\item{Bullet " #n ".}"

static const long_edit LONG_EDITS[] = {
    {{"a letter in an item", "Entry 04", 6, 0, "x"}, 1},
    {{"an item split", "Entry x04", 7, 0, "}\n\\item{"}, 26},
    {{"the two joined", "}\n\\item{04", 0, 8, ""}, 25},
    {{"an item after the last", "Entry 23.}\n", WHOLE, 0, "\\item{Entry 24.}\n"}, 1},
    {{"the last item taken away", "\\item{Entry 24.}\n", 0, WHOLE, ""}, 0},
    {{"an item before the first", "\\item{Entry 01.}", 0, 0, "\\item{Entry 00.}\n"}, 29},
    {{"the first item taken away", "\\item{Entry 00.}\n", 0, WHOLE, ""}, 28},
    {{"the list started elsewhere", "start: 3", 7, 1, "40"}, 28},
    {{"the list bulleted", "kind: numbered, start", 6, 8, "bulleted"}, 28},
    {{"a letter in an item of it", "Entry 06", 5, 0, "y"}, 1},
    {{"an item among its bullets", "\\item{Entry 07.}", 0, 0, "\\item{Entry 06b.}\n"}, 2},
    {{"the list numbered again", "kind: bulleted, start", 6, 8, "numbered"}, 29},
    {{"an item of a list in an item split", "inner one", 5, 1, "}\n\\item{"}, 4},
    {{"a letter in an item's note", "Its note", 3, 0, "z"}, 2},
    {{"an endnote in an item", "Entry 20.", 8, 0, "\\endnote{Another end.}"}, 61},
    {{"the endnote taken away", "\\endnote{Another end.}", 0, WHOLE, ""}, 60},
    {{"an item's id", "\\item(marked)", 6, 6, "renamed"}, 4},
    {{"the reference to it", "\\ref(marked)", 5, 6, "renamed"}, 0},
    {{"the paragraph before the list taken away", "Before the list.\n\n", 0, WHOLE, ""}, 0},
    {{"a heading before the list", "\\list(kind: numbered, start", 0, 0, "\\heading{New}\n\n"}, 1},
    {{"the heading taken away", "\\heading{New}\n\n", 0, WHOLE, ""}, 0},
    {{"a letter in an item in a block", "Roman 10", 6, 0, "x"}, 3},
    {{"an item there split", "Roman x10", 7, 0, "}\n\\item{"}, 19},
    {{"an endnote in an item there", "Roman 12", 8, 0, "\\endnote{Item end.}"}, 44},
    {{"that endnote taken away", "\\endnote{Item end.}", 0, WHOLE, ""}, 43},
    {{"the paragraph before that list taken away", "Opening words.\n\n", 0, WHOLE, ""}, 2},
    {{"a paragraph after that list", "Closing words", 0, 0, "After it.\n\n"}, 2},
    {{"that list's numbering", "numbering: roman", 11, 5, "alpha"}, 28},
    {{"that numbering taken away", ", numbering: alpha", 0, WHOLE, ""}, 28},
    {{"a letter in the block's own text", "Closing words", 7, 0, "s"}, 2},
    {{"an endnote in the block", "Closings", 8, 0, "\\endnote{Block end.}"}, 30},
    {{"a letter in a quote", "Quoted 12", 6, 0, "x"}, 1},
    {{"a heading in the quote", "Quoted 08", 0, 0, "\\heading{Quoted heading}\n\n"}, 2},
    {{"a letter in the quote's last heading", "In a quote", 4, 0, "s"}, 2},
    {{"the quote's last heading taken away", "\\heading(quoted){In as quote}", 0, WHOLE, ""}, 1},
    {{"an item among the bullets", "\\item{Bullet 12.}", 0, 0, "\\item{Bullet 11b.}"}, 25},
    {{"the bullets numbered", "\\list{\\item{Bullet 01.}", 5, 0, "(kind: numbered)"}, 25},
    {{"most of them taken away", BULLET(03), 0, 21 * (sizeof(BULLET(03)) - 1) + 1, ""}, 4},
    {{"a letter in one that stayed", "Bullet 02", 6, 0, "x"}, 4},
    {{"as many put back", "\\item{Bulletx 02.}", WHOLE, 0,
      BULLET(03) BULLET(04) BULLET(05) BULLET(06) BULLET(07) BULLET(08) BULLET(09) BULLET(10)
          BULLET(11) BULLET(12) BULLET(13) BULLET(14) BULLET(15) BULLET(16) BULLET(17) BULLET(18)
              BULLET(19) BULLET(20) BULLET(21) BULLET(22)},
     24},
    {{"a letter in one of those", "Bullet 12", 6, 0, "y"}, 24},
};

/* What a long block or list holds is read in parts, whose edits read no other: each gives the
 * index a build from nothing gives, which lists what reading it whole does. */
static void long_lists_are_read_in_parts(void)
{
    char text[8192];
    long_text(text, sizeof(text));
    document d;
    document_open(&d, text);
    parts_list_the_whole(&d);
    const litryn_semantic_index *x = litryn_publishing_semantics(d.graph.result);
    CHECK(!strcmp(label_of(x, litryn_semantic_find_label(x, "marked")), "11.") &&
          !strcmp(label_of(x, litryn_semantic_find_label(x, "roman")), "xxv."));
    kept_entries first = entries_keep(x);
    CHECK(first.title && strstr(first.title, "Word 23 Word 24"));
    entries_drop(&first);
    size_t failures = 0;
    for (size_t i = 0; i < sizeof(LONG_EDITS) / sizeof(*LONG_EDITS); ++i)
    {
        edit e = LONG_EDITS[i].edit;
        e.skip = e.skip == WHOLE ? strlen(e.find) : e.skip;
        const taken work = take(&d, &e, i % (test_size_reduced() ? 16 : 4) == 0, &failures);
        if (getenv("LITRYN_TEST_TRACE") || work.made > LONG_EDITS[i].made)
        {
            fprintf(stderr, "%s: %zu entries made\n", e.name, work.made);
        }
        CHECK(work.made <= LONG_EDITS[i].made);
    }
    document_close(&d);
    printf("PASS %zu edits in and beside long lists, a block and a quote; %zu allocation failures "
           "leave nothing\n",
           sizeof(LONG_EDITS) / sizeof(*LONG_EDITS), failures);
}

/* Two pages written in what stands in a paginate's text, long enough to be read in parts or not: a
 * block's are pages of the text, a quote's and an item's are none. */
static void pages_in_what_the_text_holds(void)
{
    static const struct
    {
        const char *open, *before, *after, *close;
        size_t pages;
    } forms[] = {{"\\block{\n", "", "\n\n", "}", 2},
                 {"\\quote{\n", "", "\n\n", "}", 0},
                 {"\\list{\n", "\\item{", "}\n", "}", 0}};

    for (size_t form = 0; form < sizeof(forms) / sizeof(*forms); ++form)
    {
        for (size_t count = 3; count <= 300; count *= 10)
        {
            char text[16384];
            size_t n = (size_t)snprintf(text, sizeof(text), "\\paginate(body){Before.\n\n%s",
                                        forms[form].open);
            for (size_t i = 0; i < count; ++i)
            {
                n += (size_t)snprintf(
                    text + n, sizeof(text) - n, "%sWords %zu.%s%s", forms[form].before, i,
                    i == count / 2 || i + 1 == count ? " \\page(width: 2in, height: 2in)" : "",
                    forms[form].after);
            }
            n += (size_t)snprintf(text + n, sizeof(text) - n, "%s\n\nAfter.}\n", forms[form].close);
            CHECK(n < sizeof(text));
            document d;
            document_open(&d, text);
            litryn_publishing_view v;
            CHECK(litryn_publishing_get(d.graph.result, &v) == LITRYN_OK);
            size_t bodies = 0;
            const litryn_publishing_text_chunks *chunks =
                litryn_publishing_text_chunks_of(d.graph.result, &bodies);
            CHECK(count < 300 || (bodies && litryn_driver_sequence_count(chunks->items) > count));
            CHECK(v.sequence_count == 1 && v.sequences[0].insertion_count == forms[form].pages);
            document_close(&d);
        }
    }
    puts("PASS pages written in a long block are its text's, in a long quote or list none");
}

/* `count` texts from `first` on, each a note in as many \\strong{ } more than the one before it, a
 * few of them past where a reading stops, between `before` and `after`. */
static size_t deep_notes(char *to, size_t room, size_t first, size_t count, const char *before,
                         const char *after)
{
    size_t n = 0;
    for (size_t i = first; i < first + count; ++i)
    {
        n += (size_t)snprintf(to + n, room - n, "%s", before);
        for (size_t k = 0; k < i; ++k)
        {
            n += (size_t)snprintf(to + n, room - n, "\\strong{");
        }
        n += (size_t)snprintf(to + n, room - n, "Deep\\footnote{Note %02zu.}", i);
        for (size_t k = 0; k < i; ++k)
        {
            n += (size_t)snprintf(to + n, room - n, "}");
        }
        n += (size_t)snprintf(to + n, room - n, "%s", after);
        CHECK(n < room);
    }
    return n;
}

/* What stands too deep to be read is so wherever its text is read in parts: in a quote, a list and
 * a list in a block. */
static void parts_stop_as_deep_as_the_whole(void)
{
    static char text[65536];
    size_t n = (size_t)snprintf(text, sizeof(text), "\\paginate{\\quote{\n");
    n += deep_notes(text + n, sizeof(text) - n, 1, 34, "", "\n\n");
    n += (size_t)snprintf(text + n, sizeof(text) - n, "}\n\n\\list{\n");
    n += deep_notes(text + n, sizeof(text) - n, 1, 34, "\\item{", "}\n");
    n += (size_t)snprintf(text + n, sizeof(text) - n, "}\n\n\\block{\nOf it.\n\n\\list{\n");
    n += deep_notes(text + n, sizeof(text) - n, 1, 34, "\\item{", "}\n");
    n += (size_t)snprintf(text + n, sizeof(text) - n, "}\n}\n}\n");
    CHECK(n < sizeof(text));
    document d;
    document_open(&d, text);
    parts_list_the_whole(&d);
    document_close(&d);
    puts("PASS a note too deep to be read is so in a text read in parts and in one read whole");
}

/* A text with a call to \\mark, a heading in it, a shared value shown in its prose, and a note; and
 * another that uses an artwork. */
#define COMMAND "\\command(mark, takes: blocks, returns: blocks){return doc.forward(body)}\n"

static const char CALLS[] =
    "\\use(house, file: \"house.litryn\")\n\\let(season: \"Spring\")\n"
    "\\artwork(dot){\\rectangle(x: 0in, y: 0in, width: 1in, height: 1in, fill: black)}\n"
    "\\paginate{\\heading(first){One}\n\n\\mark{\\heading(inner){Inside}}\n\n"
    "Plain \\season words\\footnote{A note.}.\n\n"
    "\\house.mark{\\heading(other){Within}}\n\nThe end.}\n\\paginate(dotted){A \\dot here.}\n";

/* What the names are after an edit, and then whether a call makes text, which evaluation alone can
 * read, how many entries there are, a heading in a call that makes none being none, and whether the
 * second text may show a shared value. */
typedef struct naming
{
    edit edit;
    bool supplied, open;
    size_t entries;
    bool shows;
} naming;

/* The graph of `d` in a project that has the library `house` or not, from `from` or whole. */
static void calls_graph(const document *d, bool supplied, const litryn_publishing_derivation *from,
                        litryn_publishing_report *out)
{
    static const char library[] = COMMAND;
    const litryn_allocator a = litryn_allocator_system();
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(a, &bank) == LITRYN_OK);
    CHECK(!supplied || litryn_library_bank_supply(bank, "house.litryn", library,
                                                  sizeof(library) - 1) == LITRYN_OK);
    *out = (litryn_publishing_report){0};
    CHECK(litryn_publishing_build_values(a, d->source, ID, d->authored, NULL, bank, NULL, NULL,
                                         NULL, from, out) == LITRYN_OK &&
          out->result);
    litryn_library_bank_destroy(bank);
}

/* What a call is written with is text the index reads where its name is a command's that makes
 * text, the document's or a library's, declared after it or supplied later, and only there: the
 * bytes of any other call stand as they are, or a value's own words. A name may be a value's until
 * an artwork has it. */
static void calls_are_read_by_the_commands(void)
{
    static const naming steps[] = {
        {{"a letter in prose", "Plain", 5, 0, "x"}, false, false, 2, false},
        {{"the command declared after the text", "The end.}\n", 10, 0, COMMAND},
         false,
         true,
         3,
         false},
        {{"a letter in prose", "Plainx", 6, 0, "y"}, false, true, 3, false},
        {{"another heading in a call", "{Inside}", 8, 0, "\n\n\\heading{Again}"},
         false,
         true,
         4,
         false},
        {{"the command renamed", "\\command(mark", 13, 0, "er"}, false, false, 2, false},
        {{"a letter in a heading in a call", "{Inside}", 7, 0, "x"}, false, false, 2, false},
        {{"renamed back", "\\command(marker", 13, 2, ""}, false, true, 4, false},
        {{"it returns a value", "returns: blocks", 9, 6, "length"}, false, false, 2, false},
        {{"it returns blocks again", "returns: length", 9, 6, "blocks"}, false, true, 4, false},
        {{"the call renamed", "\\mark{", 5, 0, "s"}, false, false, 2, false},
        {{"renamed back", "\\marks{", 5, 1, ""}, false, true, 4, false},
        {{"the library there", "Plainxy", 7, 0, "z"}, true, true, 5, false},
        {{"the command taken away", COMMAND, 0, WHOLE, ""}, true, true, 3, false},
        {{"the library gone", "Plainxyz", 5, 3, ""}, false, false, 2, false},
        {{"the library there again", "One", 3, 0, "s"}, true, true, 3, false},
        {{"the artwork renamed", "\\artwork(dot", 12, 0, "s"}, true, true, 3, true},
        {{"a letter beside its use", "A \\dot", 1, 0, "n"}, true, true, 3, true},
        {{"a value of that name", "\\let(season", 0, 0, "\\let(dot: 3)\n"}, true, true, 3, true},
        {{"it taken away", "\\let(dot: 3)\n", 0, WHOLE, ""}, true, true, 3, true},
        {{"the use renamed after it", "\\dot here", 4, 0, "s"}, true, true, 3, false},
    };
    document d;
    document_open(&d, CALLS);
    CHECK(litryn_semantic_count(litryn_publishing_semantics(d.graph.result)) == 2);
    for (size_t i = 0; i < sizeof(steps) / sizeof(*steps); ++i)
    {
        const naming *n = &steps[i];
        litryn_content_splice splice;
        size_t root_child = 0;
        (void)document_edit(&d, &n->edit, &splice, &root_child);
        const litryn_publishing_derivation from = {.last = d.graph.result, .verify = true};
        litryn_publishing_report now, cold;
        calls_graph(&d, n->supplied, &from, &now);
        calls_graph(&d, n->supplied, NULL, &cold);
        const litryn_semantic_index *x = litryn_publishing_semantics(now.result);
        const litryn_semantic_index *whole = litryn_publishing_semantics(cold.result);
        CHECK(x->stories.length == 2);
        const litryn_semantic_story *texts = x->stories.data;
        if (x->calls != n->open || litryn_semantic_count(x) != n->entries ||
            texts[1].names != n->shows)
        {
            fprintf(stderr, "%s: %zu entries, %s, the second text shows %s\n", n->edit.name,
                    litryn_semantic_count(x), x->calls ? "open" : "closed",
                    texts[1].names ? "a name" : "none");
        }
        CHECK(x->calls == n->open && litryn_semantic_count(x) == n->entries && texts[0].names &&
              texts[1].names == n->shows && !texts[1].calls);
        CHECK(texts[0].refers == n->open && !texts[1].refers);
        CHECK(litryn_publishing_makes_text(now.result) ==
              (n->supplied || place_in(&d, "returns: blocks)") != SIZE_MAX));
        index_equal(x, whole);
        litryn_publishing_report_destroy(&cold);
        litryn_publishing_report_destroy(&d.graph);
        d.graph = now;
    }
    document_close(&d);
    puts("PASS what a call is written with is read where its name is a command's that makes text");
}

/* A call in what stands as its bytes is not run, however long that is: no call is left whose text
 * could have what the references name, so what is wrong with them is told. Of one in a block that
 * is waited for. */
static void calls_in_what_stands_as_bytes(void)
{
    static const char *const holders[] = {"\\item{", "\\block{"};
    for (size_t h = 0; h < 2; ++h)
    {
        char text[4096];
        size_t n = (size_t)snprintf(text, sizeof(text), "%s%s",
                                    COMMAND "\\paginate{See \\ref(nothing).\n\n", holders[h]);
        for (size_t i = 0; i < 40; ++i)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n, "Paragraph %zu.\n\n", i);
        }
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "\\mark{\\heading{Inside}}}\n\nThe end.}\n");
        CHECK(n < sizeof(text));
        document d;
        document_open(&d, text);
        const litryn_semantic_index *x = litryn_publishing_semantics(d.graph.result);
        bool told = false;
        litryn_semantic_records_cursor at = {0};
        for (size_t i = 0; i < litryn_semantic_issue_count(x); ++i)
        {
            told |= litryn_semantic_issue_at(x, &at, i).kind == LITRYN_SEMANTIC_MISSING_TARGET;
        }
        CHECK(x->calls == (h == 1) && told == (h == 0));
        document_close(&d);
    }
    puts("PASS a call in what stands as its bytes keeps nothing about the references from being "
         "told");
}

/* A text that refers to something, wherever that is written in it, may read any of the index, and
 * another only its own numbers. */
static void texts_that_refer(void)
{
    static const struct
    {
        const char *text;
        bool refers;
    } texts[] = {
        {"\\heading(one){Plain} words\\footnote{A note.}.", false},
        {"\\contents", true},
        {"Of \\strong{more \\ref(one)}.", true},
        {"A note\\footnote{See \\link(one){there}.}.", true},
        {"\\list{\\item{Plain}\\item{See \\ref(\\title)}}", true},
        {"\\table{\\row{a | \\ref(one)}}", true},
        {"\\page-number of \\page-count", false},
        {"\\ref(\\heading(level: 1), show: title)", false},
    };

    char source[1024];
    size_t n = 0;
    for (size_t i = 0; i < sizeof(texts) / sizeof(*texts); ++i)
    {
        n += (size_t)snprintf(source + n, sizeof(source) - n, "\\paginate{%s}\n", texts[i].text);
        CHECK(n < sizeof(source));
    }
    document d;
    document_open(&d, source);
    const litryn_semantic_index *x = litryn_publishing_semantics(d.graph.result);
    CHECK(x->stories.length == sizeof(texts) / sizeof(*texts));
    for (size_t i = 0; i < x->stories.length; ++i)
    {
        const litryn_semantic_story *story = litryn_semantic_story_of(x, i);
        CHECK(story && story->story == i && story->refers == texts[i].refers);
    }
    CHECK(!litryn_semantic_story_of(x, x->stories.length) && !litryn_semantic_story_of(NULL, 0));
    document_close(&d);
    puts("PASS named references, links and contents read the index, running heads read page "
         "answers");
}

/* The bytes of a name's own in the facts holding it: none for an empty one. */
static size_t name_bytes(const char *name)
{
    return name && *name ? strlen(name) + 1 : 0;
}

/* What `f` hold if nothing but its records, their names and what aligns them is there: a name the
 * record before has is held once, as a list's items share its style and its marker. */
static size_t records_bytes(const litryn_semantic_facts *f)
{
    size_t bytes = sizeof(*f) + f->all.entries * sizeof(*f->entries) +
                   f->all.issues * sizeof(*f->issues) + f->all.references * sizeof(*f->references) +
                   f->all.empty_bodies * sizeof(*f->empty_bodies) +
                   f->all.bylines * sizeof(*f->bylines) + f->all.calls * sizeof(*f->calls) +
                   f->note_count * sizeof(*f->notes) + f->collect_count * sizeof(*f->collects) +
                   f->drawn_count * sizeof(*f->drawn);
    for (size_t i = 0; i < f->all.entries; ++i)
    {
        const litryn_semantic_entry *e = f->entries + i;
        const char *const names[] = {e->label, e->title, e->figure_kind, e->style};
        const litryn_semantic_entry *last = i ? e - 1 : NULL;
        const char *const before[] = {last ? last->label : "", last ? last->title : "",
                                      last ? last->figure_kind : "", last ? last->style : ""};
        for (size_t k = 0; k < sizeof(names) / sizeof(*names); ++k)
        {
            bytes += strcmp(names[k], before[k]) ? name_bytes(names[k]) : 0;
        }
    }
    for (size_t i = 0; i < f->all.references; ++i)
    {
        bytes += name_bytes(f->references[i].label);
    }
    for (size_t i = 0; i < f->all.calls; ++i)
    {
        bytes += name_bytes(f->calls[i].name);
    }
    return bytes;
}

/* What an item gives is one piece of memory no larger than its records and their names. */
static void facts_are_one_record(void)
{
    static const struct
    {
        const char *name, *text;
        litryn_semantic_mark item, all;
    } items[] = {
        {"a heading", "\\heading(one){Plain words}", {.entries = 1}, {.entries = 1}},
        {"a note", "Words\\footnote{A note.}.", {.entries = 1}, {.entries = 1}},
        {"a list in a note",
         "Words\\footnote{\\list(kind: numbered, style: steps){\\item{a}\\item{b}\\item(c){c}}}.",
         {.entries = 1},
         {.entries = 4}},
        {"a reference", "Words, see \\ref(one).", {.references = 1}, {.references = 1}},
        {"a call", "Words of \\term{words}.", {.calls = 1}, {.calls = 1}},
    };

    for (size_t i = 0; i < sizeof(items) / sizeof(*items); ++i)
    {
        char source[256];
        const int written = snprintf(source, sizeof(source), "\\paginate{%s}\n", items[i].text);
        CHECK(written > 0 && (size_t)written < sizeof(source));
        document d;
        document_open(&d, source);
        const litryn_semantic_index *x = litryn_publishing_semantics(d.graph.result);
        const litryn_semantic_reader from = {.source = d.source, .id = ID, .authored = d.authored};
        litryn_authored_handle item;
        CHECK(x->stories.length == 1 &&
              litryn_authored_result_child(d.authored,
                                           ((const litryn_semantic_story *)x->stories.data)->body,
                                           0, &item) == LITRYN_OK);
        test_allocator_state memory = {0};
        test_allocator_state list = {0};
        litryn_vector parts;
        CHECK(litryn_vector_init(&parts, test_allocator_make(&list),
                                 sizeof(const litryn_semantic_facts *),
                                 _Alignof(const litryn_semantic_facts *)) == LITRYN_OK);
        const litryn_semantic_unit at = {.item = item, .at = litryn_semantic_own_standing()};
        CHECK(litryn_semantic_facts_make(test_allocator_make(&memory), &from, &at, false, &parts) ==
                  LITRYN_OK &&
              parts.length == 1);
        const litryn_semantic_facts *f = *(const litryn_semantic_facts *const *)parts.data;
        const size_t least = records_bytes(f);
        CHECK(!memcmp(&f->item, &items[i].item, sizeof(f->item)) &&
              !memcmp(&f->all, &items[i].all, sizeof(f->all)));
        CHECK(memory.live_count == 1 && memory.live_bytes == f->bytes);
        CHECK(f->bytes >= least && f->bytes < least + 9 * _Alignof(max_align_t));
        printf("PASS %s is held in one record of %zu bytes\n", items[i].name, f->bytes);
        litryn_semantic_facts_drop_all(&parts);
        litryn_vector_destroy(&parts);
        CHECK(!memory.live_count && !memory.metadata_error);
        CHECK(!list.live_count && !list.metadata_error);
        document_close(&d);
    }
}

/* Numbering a written margin once is enough for every copy. A body edit that
 * advances the last heading counter must stop at the end of the body. */
static void repeated_numbers(void)
{
    static const char source[] =
        "\\document(header: {\\heading(numbering: arabic){North}\n"
        "\\list(kind: numbered){\\item{Top}}})\n"
        "\\paginate(body, footer: {\\heading(numbering: arabic){South}\n"
        "\\list(kind: numbered, start: 7){\\item{Bottom}}}){"
        "\\heading(numbering: arabic){First}\n\nBody text.\n\n"
        "\\break(page)\n\n\\heading(numbering: arabic){Second}\n\nMore text.}\n";
    document d;
    document_open(&d, source);
    const litryn_semantic_index *x = litryn_publishing_semantics(d.graph.result);
    CHECK(x->stories.length == 3 && litryn_semantic_count(x) == 6 && x->made == 6);
    /* Keep a hold so a fresh allocation can never appear to be a shared entry. */
    const litryn_semantic_numbers *before = x->numbers;
    litryn_semantic_numbers_hold(before);
    const litryn_semantic_entry *margin[4];
    const char *numbers[] = {"1", "1.", "1", "7."};
    for (size_t i = 0; i < 4; ++i)
    {
        margin[i] = litryn_semantic_at(x, 2 + i);
        CHECK(margin[i] && !margin[i]->reading && !strcmp(label_of(x, margin[i]), numbers[i]));
    }
    const edit changes[] = {
        {"a body letter", "Body text", 2, 0, "x"},
        {"a body heading", "More text", 0, 0, "\\heading(numbering: arabic){Third}\n\n"}};
    for (size_t k = 0; k < 2; ++k)
    {
        const taken work = take(&d, changes + k, false, NULL);
        x = litryn_publishing_semantics(d.graph.result);
        CHECK(work.made == k && work.stated == k && litryn_semantic_count(x) == 6 + k);
        CHECK(!strcmp(label_of(x, litryn_semantic_at(x, 1 + k)), k ? "3" : "2"));
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(litryn_semantic_at(x, 2 + k + i) == margin[i]);
        }
    }
    litryn_semantic_numbers_drop(before);
    document_close(&d);
    document_open(
        &d,
        "\\artwork(head){\\frame(area: header){\\list(kind: numbered, start: 4){\\item{Top}}}}\n"
        "\\paginate(t, margin: 2in, decorations: head){Body text.\n\n\\break(page)\n\nAfter.}\n");
    x = litryn_publishing_semantics(d.graph.result);
    CHECK(x->made == 1 && litryn_semantic_count(x) == 1);
    before = x->numbers;
    litryn_semantic_numbers_hold(before);
    const litryn_semantic_entry *art = litryn_semantic_at(x, 0);
    CHECK(art && !art->reading && !strcmp(label_of(x, art), "4."));
    const taken letter = take(&d, changes, false, NULL);
    x = litryn_publishing_semantics(d.graph.result);
    CHECK(!letter.made && !letter.stated && litryn_semantic_at(x, 0) == art);
    litryn_semantic_numbers_drop(before);
    document_close(&d);
    /* Overridden text and artwork with no placement still have a story.
     * Their counters remain separate and held across a body edit. */
    document_open(
        &d, "\\document(header: {\\list(kind: numbered){\\item{Hidden}}})\n"
            "\\artwork(extra){\\frame(area: footer){\\list(kind: numbered){\\item{Unused}}}}\n"
            "\\paginate(t, header: none){Body text.}\n");
    x = litryn_publishing_semantics(d.graph.result);
    CHECK(x->stories.length == 3 && litryn_semantic_count(x) == 2);
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_semantic_entry *entry = litryn_semantic_at(x, i);
        CHECK(entry && !entry->reading && !strcmp(label_of(x, entry), "1."));
    }
    const taken hidden = take(&d, changes, false, NULL);
    CHECK(!hidden.made && !hidden.stated);
    document_close(&d);
    /* A page written inside the edited text can itself be in the changed
     * range. Reusing the body handle alone would leave the old marker. */
    document_open(&d, "\\paginate(t, margin: 2in){Start.\n\n"
                      "\\page(p, footer: {\\list(kind: numbered, start: 5){\\item{Page}}}){}"
                      "\n\nAfter.}\n");
    const edit marker = {"a page's own list changed", "start: 5", 7, 1, "6"};
    const taken changed = take(&d, &marker, false, NULL);
    x = litryn_publishing_semantics(d.graph.result);
    CHECK(changed.made == 1 && litryn_semantic_count(x) == 1 &&
          !strcmp(label_of(x, litryn_semantic_at(x, 0)), "6."));
    document_close(&d);
    puts("PASS a body letter numbers 0 entries, a new heading 1, all four margin entries shared");
}

/* A text whose labels are told of others' numbers in every way there is: a heading's, a figure's
 * and an equation's of the headings before it, one that has none until a heading stands before it
 * and a reference to that, an item's of the one it stands in, in lists long enough to be read in
 * parts, counts begun again by hand and by a heading, and a header's, which starts afresh. */
static void told_text(char *to, size_t room)
{
    size_t n = (size_t)snprintf(
        to, room,
        "\\style(for: \\heading(level: 1), numbering: \"Part {n:I}\")\n"
        "\\style(for: \\heading(level: 2), numbering: \"{1}.{n:a}\")\n"
        "\\style(for: \\heading(level: 3), numbering: arabic, reset-at: none)\n"
        "\\style(for: \\figure, numbering: \"Fig. {1}-{n}\")\n"
        "\\style(for: \\figure(kind: plate), numbering: \"Plate {n}\")\n"
        "\\paginate(t, margin: 1in, header: {\\heading(top, numbering: arabic){Above}}){"
        "\\equation(early, numbering: \"({2}.{n})\"){z}\n\nSee \\ref(late).\n\n"
        "\\heading(one){One}\n\nWords\\footnote{First.}.\n\n\\heading(two, level: 2){Two}\n\n"
        "\\figure(f1){" PICTURE "}\n\n\\heading(deep, level: 3){Deep}\n\n"
        "\\figure(f2){" PICTURE "}\n\n\\figure(p1, kind: plate){" PICTURE "}\n\n"
        "\\list(kind: numbered, start: 3, numbering: \"{1}/{n}\"){\n");
    n += items_written(to + n, room - n, "Outer", 1, 12, "\n");
    n += (size_t)snprintf(
        to + n, room - n,
        "\\item(holds){Holds.\n\n\\list(kind: numbered, numbering: \"{p}{n:a}\"){\n");
    n += items_written(to + n, room - n, "Inner", 1, 24, "\n");
    n += (size_t)snprintf(to + n, room - n, "\\item(within){Within.}\n}\n\nAfter it.}\n");
    n += items_written(to + n, room - n, "Outer", 14, 12, "\n");
    n += (size_t)snprintf(
        to + n, room - n,
        "\\item(ends){Ends.}\n}\n\n\\heading(three){Three}\n\n\\figure(f3, start: 7){" PICTURE
        "}\n\n\\figure(f4){" PICTURE "}\n\n\\figure(p2, kind: plate){" PICTURE "}\n\n"
        "Notes\\footnote(n1){a}, \\footnote(n2){b}, \\footnote(n3, start: 9){c} and "
        "\\footnote(n4){d}.\n\n\\heading(four, level: 2){Four}\n\n\\heading(low, level: 3){Low}\n\n"
        "\\heading(five){Five}\n\n\\equation(late, numbering: \"({2}.{n})\"){y}\n\n"
        "\\figure(f5){" PICTURE
        "}\n\n\\heading(six, level: 2){Six}\n\nThe end\\footnote(n5){e}.}\n");
    CHECK(n < room);
}

static const edit TOLD_EDITS[] = {
    {"a heading before the first", "\\equation(early", 0, 0, "\\heading(zero){Zero}\n\n"},
    {"the first heading's level", "\\heading(one", 12, 0, ", level: 2"},
    {"its level again", "one, level: 2", 3, 10, ""},
    {"the first heading taken away", "\\heading(zero){Zero}\n\n", 0, WHOLE, ""},
    {"a heading that numbers in letters", "\\heading(one", 12, 0, ", numbering: alpha"},
    {"one with no number", "numbering: alpha", 11, 5, "none"},
    {"its number again", "one, numbering: none", 3, 17, ""},
    {"a heading of level 3 that begins none again", "Words", 0, 0,
     "\\heading(level: 3){Lower}\n\n"},
    {"a figure before the first", "\\figure(f1)", 0, 0, "\\figure{" PICTURE "}\n\n"},
    {"a plate before the first", "\\figure(p1", 0, 0, "\\figure(kind: plate){" PICTURE "}\n\n"},
    {"an item before the first", "\\item{Outer 01.}", 0, 0, "\\item{Outer 00.}\n"},
    {"an item of the inner list", "\\item{Inner 01.}", 0, 0, "\\item{Inner 00.}\n"},
    {"an item taken from the outer", "\\item{Outer 05.}\n", 0, WHOLE, ""},
    {"an item taken from it behind the inner list", "\\item{Outer 16.}\n", 0, WHOLE, ""},
    {"the outer list started elsewhere", "start: 3", 7, 1, "30"},
    {"the outer list's format", "{1}/{n}", 3, 1, ":"},
    {"the inner list's format without its parent's", "{p}{n:a}", 0, 3, ""},
    {"with it again", "\"{n:a}\"", 1, 0, "{p}"},
    {"a note before the others", "Words", 5, 0, "\\footnote{Zeroth.}"},
    {"a note among those of one paragraph", "\\footnote(n2)", 0, 0, "\\footnote{New.}"},
    {"a count begun again elsewhere", "start: 9", 7, 1, "20"},
    {"no longer begun again", ", start: 20", 0, WHOLE, ""},
    {"a figure's no longer either", ", start: 7", 0, WHOLE, ""},
    {"an equation before the last", "\\equation(late", 0, 0,
     "\\equation(numbering: \"({2}.{n})\"){x}\n\n"},
    {"a heading that gives both a number", "\\equation(numbering", 0, 0,
     "\\heading(level: 2){Back}\n\n"},
    {"a heading between", "\\heading(three)", 0, 0, "\\heading(between){Between}\n\n"},
    {"a heading of level 2 begun by hand", "level: 2){Four}", 8, 0, ", start: 5"},
    {"text directly behind the inner list", "\\item(within){Within.}\n}", 24, 0, "x"},
    {"a space directly behind the outer list", "\\item(ends){Ends.}\n}", 20, 0, " "},
    {"the inner list's end written again", "\\item(within){Within.}\n}", 22, 2, "\n\n}"},
    {"the outer list's too", "\\item(ends){Ends.}\n}", 18, 2, "\n\n}"},
    {"what the inner list is, spelled anew", "\\list(kind: numbered, numb", 12, 0, " "},
};

/* Each edit's index says of every entry what one built from nothing does, and states no other than
 * those whose label it changed (take). */
static void labels_are_told_of_others(void)
{
    char text[8192];
    told_text(text, sizeof(text));
    document d;
    document_open(&d, text);
    parts_list_the_whole(&d);

    static const struct
    {
        const char *id, *first, *last;
    } labels[] = {
        {"top", "1", "1"},
        {"early", "(0.1)", "(0.1)"},
        {"one", "Part I", "Part I"},
        {"two", "I.a", "I.a"},
        {"f1", "Fig. I-1", "Fig. I-2"},
        {"deep", "I.a.1", "I.a.2"},
        {"f2", "Fig. I-2", "Fig. I-3"},
        {"p1", "Plate 1", "Plate 2"},
        {"holds", "I/15", "I:42"},
        {"within", "I/15y", "I:42z"},
        {"ends", "I/28", "I:54"},
        {"three", "Part II", "Part III"},
        {"f3", "Fig. II-7", "Fig. III-1"},
        {"f4", "Fig. II-8", "Fig. III-2"},
        {"p2", "Plate 2", "Plate 3"},
        {"n1", "2", "3"},
        {"n2", "3", "5"},
        {"n3", "9", "6"},
        {"n4", "10", "7"},
        {"four", "II.a", "III.e"},
        {"low", "II.a.2", "III.e.3"},
        {"five", "Part III", "Part IV"},
        {"late", "", "(a.3)"},
        {"f5", "Fig. III-1", "Fig. IV-1"},
        {"six", "III.a", "IV.b"},
        {"n5", "11", "8"},
    };

    size_t failures = 0;
    for (size_t i = 0; i <= sizeof(TOLD_EDITS) / sizeof(*TOLD_EDITS); ++i)
    {
        const bool last = i == sizeof(TOLD_EDITS) / sizeof(*TOLD_EDITS);
        const litryn_semantic_index *x = litryn_publishing_semantics(d.graph.result);
        for (size_t k = 0; (!i || last) && k < sizeof(labels) / sizeof(*labels); ++k)
        {
            const litryn_semantic_entry *e = litryn_semantic_find_label(x, labels[k].id);
            const char *want = last ? labels[k].last : labels[k].first;
            if (!e || strcmp(label_of(x, e), want))
            {
                fprintf(stderr, "%s: \"%s\", not \"%s\"\n", labels[k].id, e ? label_of(x, e) : "",
                        want);
            }
            CHECK(e && !strcmp(label_of(x, e), want));
        }
        if (!last)
        {
            if (getenv("LITRYN_TEST_TRACE"))
            {
                fprintf(stderr, "%s\n", TOLD_EDITS[i].name);
            }
            (void)take(&d, &TOLD_EDITS[i], i % (test_size_reduced() ? 16 : 6) == 0, &failures);
        }
    }
    document_close(&d);
    printf("PASS %zu edits change the labels told of others' numbers and no other's; %zu "
           "allocation failures leave nothing\n",
           sizeof(TOLD_EDITS) / sizeof(*TOLD_EDITS), failures);
}

/* One more of what is counted moves the number of every later one, and makes none of them again. */
static void one_more_makes_no_later_one(void)
{
    static const struct
    {
        edit edit;
        size_t each; /* Of the entries of a section, those it states. */
    } more[] = {
        {{"a note", "Text 3", 6, 0, "\\footnote{New.}"}, 1},
        {{"a heading", "Text 3", 0, 0, "\\heading(numbering: arabic){New}\n\n"}, 2},
        {{"an equation", "Text 3", 0, 0, "\\equation(numbering: arabic){n}\n\n"}, 1},
        {{"a figure", "Text 3", 0, 0, "\\figure{" PICTURE "}\n\n"}, 1},
        {{"an item", "\\item{Item 3.}", 0, 0, "\\item{New.}\n"}, 1},
        {{"an item split", "Item 5.", 6, 0, ".}\n\\item{"}, 1},
        {{"an item taken away", "\\item{New.}\n", 0, WHOLE, ""}, 1},
    };

    taken work[2][sizeof(more) / sizeof(*more)];
    static const size_t sizes[2] = {30, 120};
    for (size_t k = 0; k < 2; ++k)
    {
        const size_t sections = sizes[k], room = sections * 320 + 64;
        char *text = malloc(room);
        CHECK(text);
        size_t n = (size_t)snprintf(text, room, "\\paginate{\\list(kind: numbered){\n");
        for (size_t i = 0; i < sections; ++i)
        {
            n += (size_t)snprintf(text + n, room - n, "\\item{Item %zu.}\n", i);
            CHECK(n < room);
        }
        n += (size_t)snprintf(text + n, room - n, "}\n\n");
        for (size_t i = 0; i < sections; ++i)
        {
            n += (size_t)snprintf(
                text + n, room - n,
                "\\heading(numbering: arabic){Section %zu}\n\nText %zu\\footnote{Note %zu}.\n\n"
                "\\figure{" PICTURE "}\n\n\\equation(numbering: \"{1}.{n}\"){x}\n\n",
                i, i, i);
            CHECK(n < room);
        }
        n += (size_t)snprintf(text + n, room - n, "}\n");
        CHECK(n < room);
        document d;
        document_open(&d, text);
        free(text);
        for (size_t i = 0; i < sizeof(more) / sizeof(*more); ++i)
        {
            work[k][i] = take(&d, &more[i].edit, false, NULL);
        }
        document_close(&d);
    }
    for (size_t i = 0; i < sizeof(more) / sizeof(*more); ++i)
    {
        const taken few = work[0][i], many = work[1][i];
        const bool flat = few.made == many.made && many.made <= 4 &&
                          many.stated - few.stated == more[i].each * (sizes[1] - sizes[0]);
        if (!flat)
        {
            fprintf(stderr,
                    "%s: %zu pieces made and %zu entries stated of %zu sections, %zu and %zu of "
                    "%zu\n",
                    more[i].edit.name, few.made, few.stated, sizes[0], many.made, many.stated,
                    sizes[1]);
        }
        CHECK(flat);
    }
    puts("PASS one more of what is counted states every later one, and makes none of them again");
}

/* `sections` like sections, edited near the start. */
static void work_is_flat(void)
{
    static const edit edits[] = {
        {"a letter in prose", "Text 3", 4, 0, "x"},
        {"a letter in a heading", "{Section 3}", 8, 0, "x"},
        {"a letter in a note", "Note 3", 4, 0, "x"},
        {"a paragraph split", "Textx 3", 5, 1, "\n\n"},
        {"a paragraph joined", "Textx\n\n3", 5, 2, " "},
        {"a list before the headings", "Textx 3", 0, 0, "\\list{\\item{one}\\item{two}}\n\n"},
    };
    taken work[2][sizeof(edits) / sizeof(*edits)];
    for (size_t k = 0; k < 2; ++k)
    {
        const size_t sections = k ? 400 : 40, room = sections * 128 + 32;
        char *text = malloc(room);
        CHECK(text);
        size_t n = (size_t)snprintf(text, room, "\\paginate{");
        for (size_t i = 0; i < sections; ++i)
        {
            n += (size_t)snprintf(
                text + n, room - n,
                "\\heading(h%zu){Section %zu}\n\nText %zu\\footnote{Note %zu}.\n\n", i, i, i, i);
            CHECK(n < room);
        }
        n += (size_t)snprintf(text + n, room - n, "}\n");
        CHECK(n < room);
        document d;
        document_open(&d, text);
        free(text);
        for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
        {
            work[k][i] = take(&d, &edits[i], false, NULL);
        }
        document_close(&d);
    }
    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        const taken few = work[0][i], many = work[1][i];
        const bool flat = few.made == many.made && many.made <= 8 && few.stated == many.stated &&
                          many.stated <= 8;
        if (!flat)
        {
            fprintf(stderr,
                    "%s: %zu pieces made and %zu entries stated of 40 sections, "
                    "%zu and %zu of 400\n",
                    edits[i].name, few.made, few.stated, many.made, many.stated);
        }
        CHECK(flat);
    }
    puts("PASS an edit makes as many pieces and states as many entries in 400 sections as in 40");
}

/* What holds many children is read by them wherever it stands: as much is made for an edit in one
 * among 400 as in one among 40, and what is made says what reading the text whole does (take). */
static void bodies_are_read_by_their_children(void)
{
    static const struct
    {
        const char *name, *open, *before, *after, *close;
        size_t chunks; /* An edit's, at most. */
    } forms[] = {
        {"an item", "\\list(kind: numbered){\\item{Own.\n\n", "", "\n\n",
         "}\\item{Next, see \\ref(h).}}", 9},
        {"a cell", "\\table{\\caption{Above.}\n\\row{\\cell{", "", "\n\n", "} | b}\n\\row{c | d}}",
         9},
        {"a table", "\\table{", "\\row{A | ", " | c}\n", "\\caption{Below.}}", 9},
        {"a footnote", "Words\\footnote{", "", "\n\n", "} go on\\footnote{Another.}.", 9},
        {"an endnote", "Words\\endnote{", "", "\n\n", "} go on.\n\n\\endnotes", 9},
        {"a list in a note", "Words\\footnote{Its own.\n\n\\list(kind: numbered){", "\\item{",
         "}\n", "}} go on.", 9},
        {"a table in an item of a list in a cell",
         "\\table{\\row{\\cell{\\list(kind: numbered){\\item{One.}\\item{Own.\n\n\\table{",
         "\\row{A | ", " | c}\n", "}}\\item{Three.}}} | b}\\caption{Outer.}}", 17},
        {"two notes of one item", "\\list(kind: numbered){\\item{Own\\footnote{", "", "\n\n",
         "}\\footnote{Second.}}\\item{Next.}}", 9},
    };

    static const edit edits[] = {
        {"a letter", "Child 3 ", 5, 0, "x"},
        {"a reference", "Childx 3 ", WHOLE, 0, "to \\ref(h) "},
        {"a note or a word", "Child 7 ", WHOLE, 0, "\\strong{and} "},
        {"a letter in the first", "Child 0 ", 5, 0, "y"},
        {"a letter after them all", "Last words", 4, 0, "z"},
    };

    for (size_t f = 0; f < sizeof(forms) / sizeof(*forms); ++f)
    {
        taken work[2][sizeof(edits) / sizeof(*edits)];
        for (size_t k = 0; k < 2; ++k)
        {
            const size_t children = k ? 400 : 40, room = children * 64 + 512;
            char *text = malloc(room);
            CHECK(text);
            size_t n =
                (size_t)snprintf(text, room, "\\paginate{\\heading(h){First}\n\n%s", forms[f].open);
            for (size_t i = 0; i < children; ++i)
            {
                n += (size_t)snprintf(text + n, room - n, "%sChild %zu see \\ref(h).%s",
                                      forms[f].before, i, forms[f].after);
                CHECK(n < room);
            }
            n += (size_t)snprintf(text + n, room - n, "%s\n\nLast words.}\n", forms[f].close);
            CHECK(n < room);
            document d;
            document_open(&d, text);
            free(text);
            parts_list_the_whole(&d);
            for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
            {
                edit e = edits[i];
                e.skip = e.skip == WHOLE ? strlen(e.find) : e.skip;
                work[k][i] = take(&d, &e, false, NULL);
            }
            document_close(&d);
        }
        for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
        {
            const taken few = work[0][i], many = work[1][i];
            const bool flat = few.made == many.made && few.chunks == many.chunks &&
                              many.chunks <= forms[f].chunks && few.stated == many.stated;
            if (!flat)
            {
                fprintf(stderr,
                        "%s, %s: %zu chunks, %zu entries made and %zu stated of 40 children, "
                        "%zu, %zu and %zu of 400\n",
                        forms[f].name, edits[i].name, few.chunks, few.made, few.stated, many.chunks,
                        many.made, many.stated);
            }
            CHECK(flat);
        }
    }
    puts("PASS an edit in a child of an item, a cell, a table or a note makes as much among 400 of "
         "them as among 40");
}

/* A graph may keep its declarations when the changed text contributes
 * the same nodes. One more holder makes the declaration rows immutable. */
static void graph_rows_follow_their_texts(void)
{
    document d;
    document_open(&d, "\\paginate(a){Alpha one.\n\nBeta two.\n\nGamma three.}\n"
                      "\\paginate(b){Before.\n\nAnother text.\n\nEnd.}\n");
    static const edit changes[] = {{"insert", "Beta two", 5, 0, "more "},
                                   {"other text", "Another text", 8, 0, "short "},
                                   {"with a borrower", "Gamma", 3, 0, "m"},
                                   {"join", "Beta more", 5, 5, ""},
                                   {"replace", "Another short", 8, 5, "brief"},
                                   {"first note", "Beta two", 4, 0, "\\footnote{A note.}"},
                                   {"last note", "\\footnote{A note.}", 0, WHOLE, ""}};
    const litryn_allocator a = litryn_allocator_system();
    litryn_publishing_lua_values *stand = NULL;
    CHECK(litryn_publishing_lua_values_create(a, &stand) == LITRYN_OK);
    litryn_publishing_lua_values_stand_in(stand);
    for (size_t i = 0; i < sizeof(changes) / sizeof(*changes); ++i)
    {
        const bool shared = i == 2;
        /* A request for stand-ins has no effect in a text with no Lua. */
        litryn_publishing_lua_values *values = i >= 3 ? stand : NULL;
        litryn_publishing *borrowed = NULL;
        litryn_publishing *before = d.graph.result;
        if (shared)
        {
            CHECK(litryn_publishing_borrow(a, before, &borrowed) == LITRYN_OK);
        }
        litryn_content_splice splice;
        size_t child;
        CHECK(document_edit(&d, &changes[i], &splice, &child) == 1);
        const litryn_publishing_derivation offer = {.give = &d.graph.result, .verify = true};
        litryn_publishing_report now = {0}, cold = {0};
        CHECK(litryn_publishing_build_values(a, d.source, ID, d.authored, NULL, NULL, NULL, values,
                                             NULL, &offer, &now) == LITRYN_OK &&
              now.result);
        if (shared)
        {
            CHECK(now.builds && now.result != before && d.graph.result == before);
        }
        else
        {
            CHECK(!now.builds && now.result == before && !d.graph.result);
        }
        CHECK(litryn_publishing_build_values(a, d.source, ID, d.authored, NULL, NULL, NULL, values,
                                             NULL, NULL, &cold) == LITRYN_OK &&
              cold.result);
        index_equal(litryn_publishing_semantics(now.result),
                    litryn_publishing_semantics(cold.result));
        litryn_publishing_view x, y;
        CHECK(litryn_publishing_get(now.result, &x) == LITRYN_OK &&
              litryn_publishing_get(cold.result, &y) == LITRYN_OK && x.written_story_count == 2 &&
              y.written_story_count == x.written_story_count);
        for (size_t k = 0; k < x.written_story_count; ++k)
        {
            CHECK(litryn_authored_origin_same(x.stories[k].whole, y.stories[k].whole) &&
                  litryn_authored_origin_same(x.stories[k].declaration, y.stories[k].declaration) &&
                  litryn_authored_origin_same(x.stories[k].text, y.stories[k].text));
        }
        litryn_publishing_report_destroy(&cold);
        litryn_publishing_report_destroy(&d.graph);
        litryn_publishing_destroy(borrowed);
        d.graph = now;
    }
    litryn_publishing_lua_values_destroy(stand);
    document_close(&d);
    puts("PASS graph locations follow edits to either text and respect other readers");
}

static void problems_equal(const litryn_publishing_view *x, const litryn_publishing_view *y)
{
    CHECK(x->problem_count == y->problem_count && x->missing_count == y->missing_count);
    for (size_t i = 0; i < x->problem_count; ++i)
    {
        const litryn_publishing_problem *a = x->problems + i, *b = y->problems + i;
        CHECK(a->hint == b->hint && litryn_authored_origin_same(a->origin, b->origin) &&
              litryn_authored_origin_same(a->left_out, b->left_out));
    }
    for (size_t i = 0; i < x->missing_count; ++i)
    {
        CHECK(x->missing[i].kind == y->missing[i].kind &&
              !strcmp(x->missing[i].path, y->missing[i].path));
    }
}

static void strings_equal(const char *const *x, size_t count, const char *const *y, size_t other)
{
    CHECK(count == other);
    for (size_t i = 0; i < count; ++i)
    {
        CHECK(!strcmp(x[i], y[i]));
    }
}

/* Both graphs ask the host for the same, each family where the other has it. */
static void asked_equal(const litryn_publishing_view *x, const litryn_publishing_view *y)
{
    strings_equal(x->families, x->family_count, y->families, y->family_count);
    strings_equal(x->math_fonts, x->math_font_count, y->math_fonts, y->math_font_count);
    strings_equal(x->languages, x->language_count, y->languages, y->language_count);
    CHECK(x->holds == y->holds && x->family_name_count == y->family_name_count);
    for (size_t i = 0; i < x->family_name_count; ++i)
    {
        const litryn_publishing_family_name *a = x->family_names + i, *b = y->family_names + i;
        CHECK(litryn_authored_handle_equal(a->node, b->node) && a->value == b->value &&
              a->at == b->at && a->length == b->length);
    }
}

/* An edit, and whether the declarations are read again for it. */
typedef struct standing_case
{
    edit change;
    bool whole;
} standing_case;

/* A graph offered after an edit (document_edit_round): the same one, moved, where the declarations
 * are not read again, and either way what a graph made new has. */
static void graph_follows(document *d, const edit *change, const char *behind, bool whole)
{
    const litryn_allocator a = litryn_allocator_system();
    litryn_content_splice splice;
    size_t child;
    (void)document_edit_round(d, change, behind, &splice, &child);
    litryn_publishing *before = d->graph.result;
    const litryn_publishing_derivation offer = {.give = &d->graph.result, .verify = true};
    litryn_publishing_report now = {0}, cold = {0};
    CHECK(litryn_publishing_build_values(a, d->source, ID, d->authored, NULL, NULL, NULL, NULL,
                                         NULL, &offer, &now) == LITRYN_OK &&
          now.result);
    if ((now.builds != 0) != whole)
    {
        fprintf(stderr, "%s took %zu declaration passes\n", change->name, now.builds);
    }
    CHECK((now.builds != 0) == whole && (now.result == before) == !whole);
    CHECK(litryn_publishing_build_values(a, d->source, ID, d->authored, NULL, NULL, NULL, NULL,
                                         NULL, NULL, &cold) == LITRYN_OK &&
          cold.result);
    index_equal(litryn_publishing_semantics(now.result), litryn_publishing_semantics(cold.result));
    litryn_publishing_view x, y;
    CHECK(litryn_publishing_get(now.result, &x) == LITRYN_OK &&
          litryn_publishing_get(cold.result, &y) == LITRYN_OK);
    problems_equal(&x, &y);
    asked_equal(&x, &y);
    litryn_publishing_report_destroy(&cold);
    litryn_publishing_report_destroy(&d->graph);
    d->graph = now;
}

static void graph_follows_each(document *d, const standing_case *cases, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        graph_follows(d, &cases[i].change, NULL, cases[i].whole);
    }
}

/* A document's mistakes do not make a letter in its text read the declarations again: its problems,
 * the files it misses and what was left out stay as they were, each where a graph made new has it.
 * One put right does, and so does one put in another call, where something else is left out. */
static void graph_stands_with_its_problems(void)
{
    static const standing_case cases[] = {
        {{"a letter", "Alpha", 2, 0, "x"}, false},
        {{"the text's first paragraph split", "Alxpha one", 6, 1, "\n\n"}, false},
        {{"and joined", "Alxpha\n\n", 6, 2, " "}, false},
        {{"a letter beside the missing file", "Beta ", 4, 0, "x"}, false},
        {{"its paragraph split", " two.", 0, 1, "\n\n"}, false},
        {{"and joined", "\n\ntwo.", 0, 2, " "}, false},
        {{"a paragraph more before it", "\\image", 0, 0, "More.\n\n"}, false},
        {{"another there", "More.\n\n", 0, 0, "Yet more.\n\n"}, false},
        {{"a letter beside the option given twice", "Delta", 5, 0, "x"}, false},
        {{"its paragraph split", "Deltax ", 6, 1, "\n\n"}, false},
        {{"and joined", "Deltax\n\n", 6, 2, " "}, false},
        {{"that option put right", ", height: 2in", 0, WHOLE, ""}, true},
        {{"a letter after it", "Deltax", 5, 1, ""}, false},
        {{"the missing file taken out", "\\image(\"gone.png\", width: 1in)", 0, WHOLE, "x"}, true},
        {{"a letter where it was", "Betax", 4, 1, ""}, false},
        {{"another option wrong", "Gamma", 0, 0, "\\rectangle(width: red, height: 1in) "}, true},
        {{"a letter behind it", "Gamma", 5, 0, "x"}, false}};
    document d;
    document_open(&d, "\\style(quiet, leading: red)\n"
                      "\\page(p, width: 3in, height: 3in){"
                      "\\nosuch{\\rectangle(width: 1in, height: 1in)}}\n"
                      "\\paginate(a){Alpha one.\n\nBeta \\image(\"gone.png\", width: 1in) two.\n\n"
                      "Gamma \\ref(nowhere) three.\n\n"
                      "Delta \\rectangle(width: 1in, height: 1in, height: 2in) four.}\n");
    litryn_publishing_view x;
    CHECK(litryn_publishing_get(d.graph.result, &x) == LITRYN_OK && x.problem_count >= 4 &&
          x.missing_count == 1);
    graph_follows_each(&d, cases, sizeof(cases) / sizeof(*cases));
    document_close(&d);
    puts("PASS a graph stands with its problems, missing files and what was left out");
}

/* A graph that goes on over edits keeps the kinds of figures it has met, in that order: one with no
 * figure left, and those a graph made new meets the other way round, count as they do there. */
static void graph_stands_as_its_figures_change(void)
{
#define FIGURE(kind, words) "\\figure" kind "{A drawing\\caption{" words "}}\n\n"
#define ITEMS "\\item{North}\n\\item{South}\n\\item{East}\n\\item{West}\n"
    static const standing_case cases[] = {
        {{"the only figure taken away", FIGURE("", "The first"), 0, WHOLE, ""}, true},
        {{"a letter where none is", "Alpha", 5, 0, "x"}, false},
        {{"a figure of another kind", "Beta", 0, 0, FIGURE("(kind: plate)", "A plate")}, false},
        {{"one of the default kind behind it", "Beta", 0, 0, FIGURE("", "Behind")}, false},
        {{"a letter behind it", "Beta", 0, 0, "x"}, false},
        {{"and one before them", "\\figure(kind: plate)", 0, 0, FIGURE("", "Before")}, false},
        {{"the other kind taken away", FIGURE("(kind: plate)", "A plate"), 0, WHOLE, ""}, false},
        {{"a letter behind them", "Beta", 4, 0, "x"}, false},
        {{"one of a third kind, read by its many items", "Alpha", 0, 0,
          FIGURE("(kind: map)", "A map}\n\n\\list{" ITEMS ITEMS ITEMS ITEMS "\\item{Last}")},
         true},
        {{"a letter in its last item", "Last", 4, 0, "x"}, false}};
#undef ITEMS
#undef FIGURE
    document d;
    document_open(&d, "\\paginate(a){Alpha one.\n\n\\figure{A drawing"
                      "\\caption{The first}}\n\nBeta two.}\n");
    graph_follows_each(&d, cases, sizeof(cases) / sizeof(*cases));
    document_close(&d);
    puts("PASS a graph stands as its figures and their kinds come and go");
}

/* A word in a call may name a value or a style of the document. Where it names neither, the graph
 * stands as the call comes and goes; where it does, and where it is written to, it is read again.
 */
static void graph_stands_beside_words(void)
{
    static const standing_case cases[] = {
        {{"a call with a word of its option's", "Beta", 0, 0, "\\color(red){New} "}, false},
        {{"a letter in it", "New", 3, 0, "x"}, false},
        {{"another word", "(red)", 1, 3, "blue"}, false},
        {{"a word that is a value's name", "(blue)", 1, 4, "ink"}, true},
        {{"a letter beside it", "Newx", 4, 0, "y"}, false},
        {{"a letter more, which names nothing", "(ink)", 4, 0, "y"}, true},
        {{"the value's name again", "(inky)", 4, 1, ""}, true},
        {{"that call taken out", "\\color(ink){Newxy} ", 0, WHOLE, ""}, true},
        {{"a style's name", "Beta", 0, 0, "\\format(quiet){Still} "}, true},
        {{"its letters before the last", "(quiet)", 5, 1, ""}, true},
        {{"and the last", "(quie)", 5, 0, "t"}, true},
        {{"that call taken out", "\\format(quiet){Still} ", 0, WHOLE, ""}, true},
        {{"words of two options", "Beta", 0, 0, "\\format(caps: small, digits: lining){New} "},
         false},
        {{"one of them taken out", ", digits: lining", 0, WHOLE, ""}, false},
        {{"that call taken out", "\\format(caps: small){New} ", 0, WHOLE, ""}, false},
        {{"a name in parts", "Beta", 0, 0, "\\color(ink.dark){New} "}, true},
        {{"a letter at the end", "Beta", 4, 0, "x"}, false}};
    document d;
    document_open(&d, "\\let(ink: (r: 0, g: 0, b: 100))\n\\style(quiet, italic: true)\n"
                      "\\paginate(a){Alpha \\format(quiet){one}.\n\nBeta two.}\n");
    graph_follows_each(&d, cases, sizeof(cases) / sizeof(*cases));
    document_close(&d);
    puts("PASS a graph stands beside the words that name nothing of the document's");
}

/* `count` strings with a semicolon between, and `|` between the names of a list. */
static const char *joined(const char *const *strings, size_t count, char out[128])
{
    out[0] = 0;
    for (size_t k = 0; k < count; ++k)
    {
        (void)snprintf(out + strlen(out), 128 - strlen(out), "%s%s", k ? ";" : "", strings[k]);
    }
    for (char *at = out; (at = strchr(at, LITRYN_FONT_FAMILY_SEPARATOR));)
    {
        *at = '|';
    }
    return out;
}

/* What a document asks its host for is read from its nodes. What the texts name and hold (fonts,
 * maths, Lua, code) follows the paragraphs that do: the declarations are read again only where one
 * of theirs is changed. */
static void fonts_asked_follow_the_text(void)
{
    enum
    {
        MATHS = LITRYN_PUBLISHING_HOLDS_MATHS,
        LUA = LITRYN_PUBLISHING_HOLDS_LUA,
        CODE = LITRYN_PUBLISHING_HOLDS_CODE
    };

    static const struct
    {
        edit change;
        const char *behind;
        bool whole;
        /* What is asked for then: the values of each option, a list's names with `|` between, and
         * the names of families where they are written. */
        const char *families, *math_fonts;
        size_t names;
        unsigned holds;
    } cases[] = {
        {{"a letter", "Alpha", 2, 0, "x"}, NULL, false, "Arimo", "", 1, 0},
        {{"a family", "Beta", 0, 0, "\\format(font-family: \"Tinos\"){"},
         "}",
         false,
         "Arimo;Tinos",
         "",
         2,
         0},
        {{"a letter in it", "Beta", 2, 0, "x"}, NULL, false, "Arimo;Tinos", "", 2, 0},
        {{"a letter beside it", " two.", 1, 0, "x"}, NULL, false, "Arimo;Tinos", "", 2, 0},
        {{"an Enter beside it", " xtwo.", 0, 1, "\n\n"}, NULL, false, "Arimo;Tinos", "", 2, 0},
        {{"its name changed", "Tinos", 5, 0, " Two"}, NULL, false, "Arimo;Tinos Two", "", 2, 0},
        {{"one the document names already", "\"Tinos Two\"", 0, WHOLE, "\"Arimo\""},
         NULL,
         false,
         "Arimo",
         "",
         2,
         0},
        {{"a list", "(font-family: \"Arimo\"", 14, 7, "[\"Tinos\", 12, \"Arimo\"]"},
         NULL,
         false,
         "Arimo;Tinos|Arimo",
         "",
         3,
         0},
        {{"its order", "\"Tinos\", 12, \"Arimo\"", 0, WHOLE, "\"Arimo\", \"Tinos\""},
         NULL,
         false,
         "Arimo;Arimo|Tinos",
         "",
         3,
         0},
        {{"another option of its call", "(font-family", 1, 0, "italic: true, "},
         NULL,
         false,
         "Arimo;Arimo|Tinos",
         "",
         3,
         0},
        {{"taken out", "\\format(italic: true, font-family: [\"Arimo\", \"Tinos\"]){Bexta}", 0,
          WHOLE, "Beta"},
         NULL,
         false,
         "Arimo",
         "",
         1,
         0},
        {{"a call that names nothing", "Gamma", 0, 0, "\\format(italic: true, font-size: 12pt){"},
         "}",
         false,
         "Arimo",
         "",
         1,
         0},
        {{"another value of its option", "12pt", 0, 2, "11"}, NULL, false, "Arimo", "", 1, 0},
        {{"its other option turned off", "italic: true", 8, 4, "false"},
         NULL,
         false,
         "Arimo",
         "",
         1,
         0},
        {{"that call taken out", "\\format(italic: false, font-size: 11pt){Gamma}", 0, WHOLE,
          "Gamma"},
         NULL,
         false,
         "Arimo",
         "",
         1,
         0},
        {{"a heading's level", "Gamma", 0, 0, "\\heading(level: 2){New}\n\n"},
         NULL,
         false,
         "Arimo",
         "",
         1,
         0},
        {{"the heading taken out", "\\heading(level: 2){New}\n\n", 0, WHOLE, ""},
         NULL,
         false,
         "Arimo",
         "",
         1,
         0},
        {{"a block's own space", "Gamma", 0, 0, "\\block(space-before: 12pt){"},
         "}",
         true,
         "Arimo",
         "",
         1,
         0},
        {{"the block taken out", "\\block(space-before: 12pt){Gamma}", 0, WHOLE, "Gamma"},
         NULL,
         true,
         "Arimo",
         "",
         1,
         0},
        {{"maths", "Gamma", 0, 0, "\\(x + y\\) "}, NULL, false, "Arimo", "", 1, MATHS},
        {{"a letter in them", "x + y", 5, 0, "z"}, NULL, false, "Arimo", "", 1, MATHS},
        {{"a letter in another paragraph", "Alxpha", 2, 1, ""}, NULL, false, "Arimo", "", 1, MATHS},
        {{"a font for them", "\\style(quiet, ", 14, 0, "math-font: \"Fira Math\", "},
         NULL,
         true,
         "Arimo",
         "Fira Math",
         1,
         MATHS},
        {{"code", "Delta", 0, 0, "\\verb{a b} "},
         NULL,
         false,
         "Arimo",
         "Fira Math",
         1,
         MATHS | CODE},
        {{"code of nothing", "a b", 0, WHOLE, ""},
         NULL,
         false,
         "Arimo",
         "Fira Math",
         1,
         MATHS | CODE},
        {{"code again", "\\verb{", 6, 0, "c"}, NULL, false, "Arimo", "Fira Math", 1, MATHS | CODE},
        {{"the maths taken out", "\\(x + yz\\) ", 0, WHOLE, ""},
         NULL,
         false,
         "Arimo",
         "Fira Math",
         1,
         CODE},
        {{"the code taken out", "\\verb{c} ", 0, WHOLE, ""},
         NULL,
         false,
         "Arimo",
         "Fira Math",
         1,
         0},
        {{"an equation", "Gamma", 0, 0, "\\equation{x}\n\n"},
         NULL,
         false,
         "Arimo",
         "Fira Math",
         1,
         MATHS},
        {{"Lua", "\\paginate(a)", 0, 0, "\\lua{return 1}\n"},
         NULL,
         true,
         "Arimo",
         "Fira Math",
         1,
         MATHS | LUA},
        {{"a letter before it", "Alpha", 2, 0, "x"},
         NULL,
         false,
         "Arimo",
         "Fira Math",
         1,
         MATHS | LUA},
        {{"which may make code", "return 1", 7, 1, "doc.verb('a')"},
         NULL,
         true,
         "Arimo",
         "Fira Math",
         1,
         MATHS | LUA | CODE},
        {{"the Lua taken out", "\\lua{return doc.verb('a')}\n", 0, WHOLE, ""},
         NULL,
         true,
         "Arimo",
         "Fira Math",
         1,
         MATHS}};

    document d;
    document_open(&d, "\\style(quiet, font-family: \"Arimo\")\n"
                      "\\paginate(a){Alpha one.\n\nBeta two.\n\nGamma three.\n\nDelta four.}\n");
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        graph_follows(&d, &cases[i].change, cases[i].behind, cases[i].whole);
        litryn_publishing_view x;
        CHECK(litryn_publishing_get(d.graph.result, &x) == LITRYN_OK);
        char families[128], math_fonts[128];
        if (strcmp(joined(x.families, x.family_count, families), cases[i].families) ||
            strcmp(joined(x.math_fonts, x.math_font_count, math_fonts), cases[i].math_fonts) ||
            x.family_name_count != cases[i].names || x.holds != cases[i].holds)
        {
            fprintf(stderr, "%s: families %s, for maths %s, %zu names, holds %u\n",
                    cases[i].change.name, families, math_fonts, x.family_name_count, x.holds);
            CHECK(false);
        }
    }
    document_close(&d);
    /* An option left out, given a second time, hides no use of a style where its value is no name:
     * one that names a font as any other. */
    static const char *const twice[] = {
        "leading: 12pt, leading: 13pt", "font-family: \"Tinos\", font-family: \"Arimo\"",
        "math-font: \"Tinos\", math-font: \"Arimo\"", "language: \"da\", language: \"de\""};
    for (size_t i = 0; i < sizeof(twice) / sizeof(*twice); ++i)
    {
        char text[160];
        litryn_publishing_view x;
        (void)snprintf(text, sizeof(text), "\\style(quiet, %s)\n\\paginate(a){One.}\n", twice[i]);
        document_open(&d, text);
        CHECK(litryn_publishing_get(d.graph.result, &x) == LITRYN_OK && x.problem_count == 1 &&
              x.style_count == 1 && x.styles[0].references_known && !x.styles[0].name_references);
        document_close(&d);
    }
    puts("PASS what is asked of the fonts follows the options, maths, code and Lua of a text");
}

/* So are the languages: the tag that a string or a word spells, wherever below its option it
 * stands, once however often it is written. */
static void languages_asked_follow_the_text(void)
{
    static const struct
    {
        edit change;
        const char *behind;
        bool whole;
        const char *languages;
    } cases[] = {
        {{"a letter", "Alpha", 2, 0, "x"}, NULL, false, "en-gb"},
        {{"a language", "Beta", 0, 0, "\\format(language: \"DA\"){"}, "}", false, "en-gb;da"},
        {{"a letter in it", "Beta", 2, 0, "x"}, NULL, false, "en-gb;da"},
        {{"an Enter beside it", " two.", 0, 1, "\n\n"}, NULL, false, "en-gb;da"},
        {{"a word in its place", "\"DA\"", 0, WHOLE, "\n  nb-NO"}, NULL, false, "en-gb;nb-no"},
        {{"lines more before it", "\n  nb", 0, 0, "\n  \n"}, NULL, false, "en-gb;nb-no"},
        {{"its end taken off", "nb-NO", 2, 3, ""}, NULL, false, "en-gb;nb"},
        {{"no tag", "\n  nb)", 5, 0, ".x"}, NULL, true, "en-gb"},
        {{"that tag again", "nb.x", 2, 2, ""}, NULL, true, "en-gb;nb"},
        {{"one the document names already", " Gamma", 0, 0, "\\format(language: nb){x}"},
         NULL,
         false,
         "en-gb;nb"},
        {{"the first of the two taken out", "\\format(language: \n  \n\n  nb){Bexta}", 0, WHOLE,
          "Beta"},
         NULL,
         false,
         "en-gb;nb"},
        {{"and the other", "\\format(language: nb){x}", 0, WHOLE, ""}, NULL, false, "en-gb"},
        {{"the style's", ", language: en-GB", 0, WHOLE, ""}, NULL, true, ""}};

    document d;
    document_open(&d, "\\style(quiet, leading: 12pt, language: en-GB)\n"
                      "\\paginate(a){Alpha one.\n\nBeta two.\n\nThree Gamma.}\n");
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        graph_follows(&d, &cases[i].change, cases[i].behind, cases[i].whole);
        litryn_publishing_view x;
        char languages[128];
        CHECK(litryn_publishing_get(d.graph.result, &x) == LITRYN_OK);
        if (strcmp(joined(x.languages, x.language_count, languages), cases[i].languages))
        {
            fprintf(stderr, "%s: languages %s\n", cases[i].change.name, languages);
            CHECK(false);
        }
    }
    document_close(&d);
    puts("PASS the languages a text names follow its options");
}

/* What is left out for a problem hangs on what holds it: the declarations are read again where a
 * missing file's picture is put in a format or another call, and where its paragraph is. */
static void left_out_follows_its_holder(void)
{
#define IMAGE "\\image(\"gone.png\", width: 1in)"

    static const struct
    {
        edit change;
        const char *behind;
        bool whole;
        size_t missing;
    } cases[] = {{{"a letter before it", "Beta ", 4, 0, "x"}, NULL, false, 1},
                 {{"put in bold", IMAGE, 0, 0, "\\strong{"}, "}", true, 1},
                 {{"a letter before it", "Betax", 5, 0, "y"}, NULL, false, 1},
                 {{"its bold split off", "\\strong", 0, 0, "\n\n"}, NULL, false, 1},
                 {{"its paragraph put in a block", "\\strong{" IMAGE "} two.", 0, 0, "\\block{"},
                  "}",
                  true,
                  1},
                 {{"a letter before it", "Betaxy", 6, 0, "z"}, NULL, false, 1},
                 {{"put in an option", IMAGE, 0, 0, "\\format(fill: "}, "){a}", true, 0},
                 {{"a letter before it", "Betaxyz", 7, 0, "a"}, NULL, false, 0}};

    document d;
    document_open(&d, "\\paginate(a){Alpha one.\n\nBeta " IMAGE " two.\n\nGamma.}\n");
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        litryn_publishing_view x;
        graph_follows(&d, &cases[i].change, cases[i].behind, cases[i].whole);
        CHECK(litryn_publishing_get(d.graph.result, &x) == LITRYN_OK &&
              x.missing_count == cases[i].missing);
    }
    document_close(&d);
#undef IMAGE
    puts("PASS what is left out follows what holds it");
}

/* What the declarations ask of a text hangs on what they look for alone: a paragraph more in a
 * box, or beside a call they read, is nothing to them. */
static void graph_stands_beside_its_calls(void)
{
    static const standing_case cases[] = {
        {{"a letter in a box", "In one", 2, 0, "x"}, false},
        {{"an Enter in it", "Inx one", 3, 1, "\n\n"}, false},
        {{"an Enter before every call", "Before ", 6, 1, "\n\n"}, false},
        {{"an Enter between them", " then ", 0, 1, "\n\n"}, false},
        {{"Backspace", "\n\nthen ", 0, 2, " "}, false},
        {{"an Enter after them", "last}.", 5, 0, "\n\n"}, false},
        {{"a word made bold", "then ", 0, 4, "\\strong{then}"}, false},
        {{"an Enter in a frame's text", "There", 0, 0, "Here.\n\n"}, false}};
    document d;
    document_open(&d, "\\let(season: \"Spring\")\n\\style(note, fill: black)\n"
                      "\\paginate(a){Before \\season and \\link(\"there\"){on} then "
                      "\\ref(first) at \\color(red){last}.\n\n"
                      "\\block(style: note){In one.\n\nIn two.}\n\n"
                      "\\heading(first){Found}\n\nEnd.}\n"
                      "\\page(p, width: 4in, height: 4in){"
                      "\\frame(f, x: 0in, y: 0in, width: 3in, height: 3in){Set.\n\nThere.}}\n");
    graph_follows_each(&d, cases, sizeof(cases) / sizeof(*cases));
    document_close(&d);
    puts("PASS a graph stands while paragraphs come and go beside the calls it read");
}

/* Whether one block is all of a text is asked of the text, and again after each edit in it: while
 * the answer is the same it does not matter which paragraphs gave it. */
static void graph_stands_in_its_wrapper(void)
{
    static const standing_case cases[] = {
        {{"an Enter in the text's first words", "First", 2, 0, "\n\n"}, false},
        {{"Backspace", "Fi\n\nrst", 2, 2, ""}, false},
        {{"the first paragraph taken out", "First.\n\n", 0, WHOLE, ""}, false},
        {{"all but the block taken out", "Second.\n\n", 0, WHOLE, ""}, true},
        {{"a letter in the block", "In one", 2, 0, "x"}, false},
        {{"an Enter in it", "Inx one", 3, 1, "\n\n"}, false},
        {{"blank lines before it", "\\block", 0, 0, "\n\n"}, false},
        {{"text before it", "\\block", 0, 0, "Third.\n\n"}, true},
        {{"a letter there", "Third", 5, 0, "x"}, false}};
    document d;
    document_open(&d, "\\style(note, fill: black)\n\\paginate(a){First.\n\nSecond.\n\n"
                      "\\block(style: note){In one.\n\nIn two.}}\n");
    graph_follows_each(&d, cases, sizeof(cases) / sizeof(*cases));
    document_close(&d);
    puts("PASS a graph stands while one block, or none, is all of a text");
}

/* A site inserted in a text can require a new pass over declarations.
 * So can different answers from outside the text. Reuse the same count
 * buffer and bank across changes to their contents. */
static void graph_inputs_follow_their_owners(void)
{
    document d;
    document_open(&d, COMMAND "\\let(season: \"Spring\")\n"
                              "\\paginate(body,margin:1in){\\heading(first){One}\n\n"
                              "Plain \\season words.\n\nTwo more.\n\nEnd.}\n");

    enum supplied
    {
        UNCHANGED,
        MORE_PAGES,
        STAND_INS,
        NEW_BANK,
        NEW_BYTES
    };

    static const struct
    {
        edit change;
        enum supplied input;
        bool whole;
    } changes[] = {
        {{"declaration", "Spring", 0, 6, "Summer"}, UNCHANGED, true},
        {{"reference", "Two more.", 4, 0, "\\ref(first) "}, UNCHANGED, false},
        {{"ordinary", "End.", 1, 0, "x"}, UNCHANGED, false},
        {{"second page", "Ex", 1, 0, "x"}, MORE_PAGES, true},
        {{"same page count", "Ex", 1, 0, "x"}, UNCHANGED, false},
        {{"untrusted", "Ex", 1, 0, "x"}, STAND_INS, true},
        {{"same trust", "Ex", 1, 0, "x"}, UNCHANGED, false},
        {{"file bank", "Ex", 1, 0, "x"}, NEW_BANK, true},
        {{"same bank", "Ex", 1, 0, "x"}, UNCHANGED, false},
        {{"file supplied", "Ex", 1, 0, "x"}, NEW_BYTES, true},
        {{"same generation", "Ex", 1, 0, "x"}, UNCHANGED, false},
        {{"page in prose", "Ex", 0, 0, "\\page(q,width:2in,height:2in) "}, UNCHANGED, true}};

    const litryn_allocator a = litryn_allocator_system();
    litryn_library_bank *bank = NULL;
    litryn_publishing_lua_values *values = NULL;
    unsigned length = 1;
    const litryn_publishing_occurrences layout = {.counts = &length, .count = 1};
    for (size_t i = 0; i < sizeof(changes) / sizeof(*changes); ++i)
    {
        litryn_content_splice splice;
        size_t child;
        switch (changes[i].input)
        {
            case MORE_PAGES:
                length = 2;
                break;
            case STAND_INS:
                CHECK(litryn_publishing_lua_values_create(a, &values) == LITRYN_OK);
                litryn_publishing_lua_values_stand_in(values);
                break;
            case NEW_BANK:
                CHECK(litryn_library_bank_create(a, &bank) == LITRYN_OK);
                break;
            case NEW_BYTES:
                CHECK(litryn_library_bank_supply_asset(bank, "mark.png", "X", 1) == LITRYN_OK);
                break;
            case UNCHANGED:
                break;
        }
        /* Of one revision there is one graph while all else it was made from stands. */
        litryn_publishing *before = d.graph.result;
        const litryn_publishing_derivation lent = {.last = before, .verify = true};
        litryn_publishing_report now = {0}, cold = {0};
        CHECK(litryn_publishing_build_values(a, d.source, ID, d.authored, &layout, bank, NULL,
                                             values, NULL, &lent, &now) == LITRYN_OK &&
              now.result);
        CHECK((now.result == before) == (i && changes[i].input == UNCHANGED) &&
              (now.result == before) == !now.builds);
        litryn_publishing_report_destroy(&now);
        (void)document_edit(&d, &changes[i].change, &splice, &child);
        const litryn_publishing_derivation offer = {.give = &d.graph.result, .verify = true};
        CHECK(litryn_publishing_build_values(a, d.source, ID, d.authored, &layout, bank, NULL,
                                             values, NULL, &offer, &now) == LITRYN_OK &&
              now.result);
        CHECK(litryn_publishing_build_values(a, d.source, ID, d.authored, &layout, bank, NULL,
                                             values, NULL, NULL, &cold) == LITRYN_OK &&
              cold.result);
        if ((now.builds != 0) != changes[i].whole)
        {
            fprintf(stderr, "%s took %zu declaration passes\n", changes[i].change.name, now.builds);
        }
        CHECK((now.builds != 0) == changes[i].whole);
        CHECK(changes[i].whole ? d.graph.result == before && now.result != before
                               : !d.graph.result && now.result == before);
        index_equal(litryn_publishing_semantics(now.result),
                    litryn_publishing_semantics(cold.result));
        litryn_publishing_view x, y;
        CHECK(litryn_publishing_get(now.result, &x) == LITRYN_OK &&
              litryn_publishing_get(cold.result, &y) == LITRYN_OK && x.page_count == y.page_count &&
              x.outside.files == y.outside.files &&
              x.outside.lua_stands_in == y.outside.lua_stands_in);
        litryn_publishing_report_destroy(&cold);
        litryn_publishing_report_destroy(&d.graph);
        d.graph = now;
    }
    document_close(&d);
    litryn_publishing_lua_values_destroy(values);
    litryn_library_bank_destroy(bank);
    puts("PASS graph declarations, sites, sizing, trust and bank generations");
}

/* A field can read a number or a spelling from a caller's answers.
 * Only that table, while unchanged, still proves the same result.
 * A table awaiting an answer needs its miss reported on each build. */
static void graph_answers(bool spelled)
{
    const litryn_allocator a = litryn_allocator_system();
    document d;
    document_open(
        &d, spelled
                ? "\\command(ink, inputs: (n: 1), subject: n, returns: color){ return 1 }\n"
                  "\\let(shade: black)\n"
                  "\\page(p,width:4in,height:4in){\\rectangle(x:1in,y:1in,width:1in,height:1in,"
                  "fill:shade)}\n"
                : "\\command(inset, inputs: (n: 1), subject: n, returns: length){ return 1 }\n"
                  "\\story(s,through:[f]){One.}\n"
                  "\\page(p,width:8in,height:9in){\\frame(f,x:1in,y:1in,width:3in,height:3in)}\n");
    litryn_content_splice splice;
    size_t child;
    const edit call = spelled ? (edit){"colour", "black", 0, WHOLE, "\\ink(1)"}
                              : (edit){"length", "x:1in", 2, 3, "\\inset(1)"};
    (void)document_edit(&d, &call, &splice, &child);
    litryn_publishing_report_destroy(&d.graph);
    litryn_publishing_lua_values *values = NULL, *fresh = NULL;
    CHECK(litryn_publishing_lua_values_create(a, &values) == LITRYN_OK &&
          litryn_publishing_lua_values_create(a, &fresh) == LITRYN_OK);
    CHECK(litryn_publishing_build_values(a, d.source, ID, d.authored, NULL, NULL, NULL, values,
                                         NULL, NULL, &d.graph) == LITRYN_OK &&
          !d.graph.result && d.graph.hint == LITRYN_PUBLISHING_HINT_LUA_TRUST &&
          litryn_publishing_lua_values_misses(values) == 1);
    litryn_publishing_report_destroy(&d.graph);
    const unsigned char blue[] = "(r: 0, g: 0, b: 255)";
    const litryn_quantity length = {.kind = LITRYN_QUANTITY_LENGTH,
                                    .as.length = {.absolute = {2, 1, false}, .em = {0, 1, false}}};
    CHECK((spelled ? litryn_publishing_lua_values_draw(values, 0, LITRYN_PUBLISHING_LUA_VALUE, blue,
                                                       sizeof(blue) - 1)
                   : litryn_publishing_lua_values_answer(values, 0, LITRYN_PUBLISHING_LUA_VALUE,
                                                         length)) == LITRYN_OK);
    CHECK(litryn_publishing_build_values(a, d.source, ID, d.authored, NULL, NULL, NULL, values,
                                         NULL, NULL, &d.graph) == LITRYN_OK &&
          d.graph.result);
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(d.graph.result, &v) == LITRYN_OK &&
          v.lua_reading_count == (spelled ? 0u : 1u));
    const edit prefix = {"before the command", "\\command", 0, 0, "-- A line.\n"};
    litryn_publishing_derivation offer = {.give = &d.graph.result, .verify = true};
    litryn_publishing_report next = {0};
    (void)document_edit(&d, &prefix, &splice, &child);
    CHECK(litryn_publishing_build_values(a, d.source, ID, d.authored, NULL, NULL, NULL, values,
                                         NULL, &offer, &next) == LITRYN_OK &&
          next.result && !next.builds && !d.graph.result);
    litryn_publishing_report_destroy(&d.graph);
    d.graph = next;
    offer.verify = false;
    (void)document_edit(&d, &prefix, &splice, &child);
    CHECK(litryn_publishing_build_values(a, d.source, ID, d.authored, NULL, NULL, NULL, fresh, NULL,
                                         &offer, &next) == LITRYN_OK &&
          !next.result && d.graph.result && next.hint == LITRYN_PUBLISHING_HINT_LUA_TRUST &&
          litryn_publishing_lua_values_misses(fresh) == 1);
    litryn_publishing_report_destroy(&next);
    litryn_publishing_lua_values_stand_in(fresh);
    for (unsigned i = 0; i < 2; ++i)
    {
        (void)document_edit(&d, &prefix, &splice, &child);
        CHECK(litryn_publishing_build_values(a, d.source, ID, d.authored, NULL, NULL, NULL, fresh,
                                             NULL, &offer, &next) == LITRYN_OK &&
              next.result && next.builds && litryn_publishing_lua_values_misses(fresh) == 1);
        litryn_publishing_report_destroy(&d.graph);
        d.graph = next;
    }
    document_close(&d);
    litryn_publishing_lua_values_destroy(fresh);
    litryn_publishing_lua_values_destroy(values);
}

/* The first caller owns its graph until a build takes it over. A later
 * failure drops the taken graph, including both generations' chunks, and
 * leaves the report as it was. */
static void graph_failure_ownership(void)
{
    size_t kept = 0, consumed = 0;
    for (size_t n = 1;; ++n)
    {
        test_allocator_state memory = {0};
        const litryn_allocator a = test_allocator_make(&memory);
        document d;
        document_open_with(&d, "\\paginate{Alpha.\n\nBeta two.\n\nGamma three.}\n", a);
        litryn_content_splice splice;
        size_t child;
        const edit type = {"letter", "Beta two", 5, 0, "x"};
        CHECK(document_edit(&d, &type, &splice, &child) == 1);
        litryn_publishing *before = d.graph.result;
        const litryn_publishing_derivation offer = {.give = &d.graph.result, .verify = true};
        litryn_publishing_report report = {.builds = SIZE_MAX};
        memory.fail_on_attempt = memory.attempts + n;
        const litryn_result r = litryn_publishing_build_values(
            a, d.source, ID, d.authored, NULL, NULL, NULL, NULL, NULL, &offer, &report);
        const bool failed = memory.attempts >= memory.fail_on_attempt;
        if (failed)
        {
            CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && report.builds == SIZE_MAX && !report.result);
            if (d.graph.result)
            {
                CHECK(d.graph.result == before);
                ++kept;
            }
            else
            {
                ++consumed;
            }
        }
        else
        {
            CHECK(r == LITRYN_OK && !d.graph.result && !report.builds && report.result == before);
        }
        litryn_publishing_report_destroy(&report);
        document_close(&d);
        CHECK(!memory.live_count && !memory.metadata_error);
        if (!failed)
        {
            break;
        }
    }
    CHECK(kept && consumed);
    puts("PASS graph allocation failures before and after ownership changes");
}

int main(void)
{
    graph_rows_follow_their_texts();
    graph_stands_with_its_problems();
    graph_stands_as_its_figures_change();
    graph_stands_beside_words();
    fonts_asked_follow_the_text();
    languages_asked_follow_the_text();
    left_out_follows_its_holder();
    graph_stands_beside_its_calls();
    graph_stands_in_its_wrapper();
    graph_inputs_follow_their_owners();
    graph_answers(true);
    graph_answers(false);
    graph_failure_ownership();
    document d;
    size_t failures = 0;
    document_open(&d, TEXT);
    const litryn_semantic_numbers *first = litryn_publishing_semantics(d.graph.result)->numbers;
    kept_entries begun = entries_keep(litryn_publishing_semantics(d.graph.result));
    litryn_semantic_numbers_hold(first);
    for (size_t i = 0; i < sizeof(EDITS) / sizeof(*EDITS); ++i)
    {
        if (getenv("LITRYN_TEST_TRACE"))
        {
            fprintf(stderr, "%s\n", EDITS[i].name);
        }
        (void)take(&d, &EDITS[i], !test_size_reduced() || i % 4 == 0, &failures);
        const litryn_semantic_index *x = litryn_publishing_semantics(d.graph.result);
        kept_entries now = entries_keep(x);
        read_same_told(first, &begun, x, &now, false);
        entries_drop(&now);
    }
    litryn_semantic_numbers_drop(first);
    entries_drop(&begun);
    document_close(&d);
    printf("PASS %zu edits each give the index a build from nothing gives and state what they "
           "changed; %zu allocation failures leave nothing\n",
           sizeof(EDITS) / sizeof(*EDITS), failures);
    long_lists_are_read_in_parts();
    parts_stop_as_deep_as_the_whole();
    pages_in_what_the_text_holds();
    calls_are_read_by_the_commands();
    calls_in_what_stands_as_bytes();
    texts_that_refer();
    facts_are_one_record();
    work_is_flat();
    labels_are_told_of_others();
    one_more_makes_no_later_one();
    bodies_are_read_by_their_children();
    repeated_numbers();
    return 0;
}
