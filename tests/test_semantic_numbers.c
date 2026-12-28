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

/* The pieces an edit's index made, and the entries it states as changed. */
typedef struct taken
{
    size_t made, stated;
} taken;

/* Takes one edit: the graph derived from the last, and with `sweep` every allocation of that build
 * failing in turn. */
static taken take(document *d, const edit *e, bool sweep, size_t *failures)
{
    const litryn_allocator a = litryn_allocator_system();
    size_t root_child = 0, chunks = 0;
    litryn_content_splice splice;
    CHECK(document_edit(d, e, &splice, &root_child) == 1);
    const litryn_semantic_index *before = litryn_publishing_semantics(d->graph.result);
    kept_entries was = entries_keep(before);
    litryn_publishing_derivation from = {.pages = litryn_publishing_page_chunks_of(d->graph.result),
                                         .semantics = before->numbers,
                                         .root_child = root_child,
                                         .splices = &splice,
                                         .splice_count = 1};
    from.last = litryn_publishing_text_chunks_of(d->graph.result, &chunks);
    from.last_count = chunks;
    for (size_t failure = 1; sweep; ++failure)
    {
        test_allocator_state memory = {.fail_on_attempt = failure};
        litryn_publishing_report r = {0};
        const litryn_result s =
            litryn_publishing_build_values(test_allocator_make(&memory), d->source, ID, d->authored,
                                           NULL, NULL, NULL, NULL, &from, &r);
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
                                         &from, &now) == LITRYN_OK &&
          now.result);
    from.verify = true;
    CHECK(litryn_publishing_build_values(a, d->source, ID, d->authored, NULL, NULL, NULL, NULL,
                                         &from, &checked) == LITRYN_OK &&
          checked.result);
    litryn_publishing_report_destroy(&checked);
    CHECK(litryn_publishing_build_values(a, d->source, ID, d->authored, NULL, NULL, NULL, NULL,
                                         NULL, &cold) == LITRYN_OK &&
          cold.result);
    /* The new index stands without the graph it was made from; only the last numbers are read. */
    const litryn_semantic_numbers *last = before->numbers;
    litryn_semantic_numbers_hold(last);
    litryn_publishing_report_destroy(&d->graph);
    d->graph = now;
    const litryn_semantic_index *x = litryn_publishing_semantics(now.result);
    const litryn_semantic_index *whole = litryn_publishing_semantics(cold.result);
    index_equal(x, whole);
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
    const taken work = {.made = x->made, .stated = changes.changed.length};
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
                                         from, out) == LITRYN_OK &&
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
        litryn_publishing_derivation from = {0};
        const size_t count = document_edit(&d, &n->edit, &splice, &root_child);
        from = (litryn_publishing_derivation){
            .pages = litryn_publishing_page_chunks_of(d.graph.result),
            .semantics = litryn_publishing_semantics(d.graph.result)->numbers,
            .root_child = root_child,
            .splices = &splice,
            .splice_count = count,
            .verify = true};
        from.last = litryn_publishing_text_chunks_of(d.graph.result, &from.last_count);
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

/* What `f` hold if nothing but its records, their names and what aligns them is there: a list's
 * items share the name of its style. */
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
        const bool shared = i && !strcmp(e->style, e[-1].style);
        bytes += name_bytes(e->label) + name_bytes(e->number) + name_bytes(e->title) +
                 name_bytes(e->figure_kind) + (shared ? 0 : name_bytes(e->style));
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
        const litryn_semantic_facts *f = NULL;
        CHECK(litryn_semantic_facts_make(test_allocator_make(&memory), &from, item, &f) ==
              LITRYN_OK);
        const size_t least = records_bytes(f);
        CHECK(!memcmp(&f->item, &items[i].item, sizeof(f->item)) &&
              !memcmp(&f->all, &items[i].all, sizeof(f->all)));
        CHECK(memory.live_count == 1 && memory.live_bytes == f->bytes);
        CHECK(f->bytes >= least && f->bytes < least + 9 * _Alignof(max_align_t));
        printf("PASS %s is held in one record of %zu bytes\n", items[i].name, f->bytes);
        litryn_semantic_facts_drop(f);
        CHECK(!memory.live_count && !memory.metadata_error);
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
        CHECK(margin[i] && !margin[i]->reading && !strcmp(margin[i]->number, numbers[i]));
    }
    const edit changes[] = {
        {"a body letter", "Body text", 2, 0, "x"},
        {"a body heading", "More text", 0, 0, "\\heading(numbering: arabic){Third}\n\n"}};
    for (size_t k = 0; k < 2; ++k)
    {
        const taken work = take(&d, changes + k, false, NULL);
        x = litryn_publishing_semantics(d.graph.result);
        CHECK(work.made == k && work.stated == k && litryn_semantic_count(x) == 6 + k);
        CHECK(!strcmp(litryn_semantic_at(x, 1 + k)->number, k ? "3" : "2"));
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
    CHECK(art && !art->reading && !strcmp(art->number, "4."));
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
        CHECK(entry && !entry->reading && !strcmp(entry->number, "1."));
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
          !strcmp(litryn_semantic_at(x, 0)->number, "6."));
    document_close(&d);
    puts("PASS a body letter numbers 0 entries, a new heading 1, all four margin entries shared");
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

int main(void)
{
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
    calls_are_read_by_the_commands();
    texts_that_refer();
    facts_are_one_record();
    work_is_flat();
    repeated_numbers();
    return 0;
}
