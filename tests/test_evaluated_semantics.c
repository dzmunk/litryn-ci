/* The index of what a document's calls make as they are evaluated (SCRIPTING "Generated
 * semantics"): what a call made keeps its name whatever changes before the call, and the realized
 * text finds each entry by the name the index gave it. */
#include "document_pass.h"
#include "document_policy.h"
#include "semantic_documents.h"
#include "text_bytes.h"
#include "text_notes.h"
#include <stdint.h>
#include <stdio.h>

/* What the commands of the text make: a numbered heading and a reference to it; two notes; the same
 * words twice with an equation between; a caption and a table; and an equation after a note that
 * holds one. */
#define COMMANDS \
    "\\command(sec, inputs: (name: symbol), takes: inline, returns: blocks){\n" \
    "  return doc.content{doc.heading{level = 1, numbering = 'arabic', id = name,\n" \
    "      body = doc.content{'T ', doc.forward(body)}}, 'See ', doc.ref{target = name}, '.'}\n" \
    "}\n" \
    "\\command(noted, takes: inline){\n" \
    "  return doc.content{doc.forward(body), doc.footnote{body = doc.content{'On ',\n" \
    "      doc.forward(body)}}, ' and', doc.footnote{body = 'more'}}\n" \
    "}\n" \
    "\\command(twice, takes: blocks, returns: blocks){\n" \
    "  return doc.content{doc.forward(body), doc.equation{body = 'b', id = 'eq'},\n" \
    "      doc.forward(body)}\n" \
    "}\n" \
    "\\command(captioned, returns: blocks){\n" \
    "  return doc.content{doc.figure{id = 'fig', body = {doc.caption{body = 'A caption'}}},\n" \
    "      doc.table{body = {doc.row{body = {'a', 'b'}}}}}\n" \
    "}\n" \
    "\\command(deep, returns: blocks){\n" \
    "  return doc.content{'A note', doc.footnote{body = doc.content{'It holds ',\n" \
    "      doc.equation{body = 'c', id = 'low'}}}, doc.equation{body = 'd', id = 'high'}}\n" \
    "}\n"

static const char TEXT[] =
    COMMANDS "\\paginate(s){First words.\n\n\\sec(name: one){One}\n\n"
             "A \\noted{word} here, \\noted{other} there.\n\n"
             "\\twice{\\heading(level: 2){Within}\n\n\\sec(name: two){Two}}\n\n\\captioned\n\n"
             "\\deep\n\nA note\\footnote{With \\strong{words}.} of the text.\n\nLast words.}\n";

enum
{
    ENTRIES = 32
};

/* The graph of the source as it is, from the last one as a session makes it, and the request to
 * evaluate it. */
static void graph_built(document *d, litryn_document_request *request)
{
    const litryn_allocator a = litryn_allocator_system();
    const litryn_publishing_derivation from = {.last = d->graph.result};
    litryn_publishing_report now;
    CHECK(litryn_publishing_build_values(a, d->source, ID, d->authored, NULL, NULL, NULL, NULL,
                                         NULL, &from, &now) == LITRYN_OK &&
          now.result);
    litryn_publishing_report_destroy(&d->graph);
    d->graph = now;
    *request = document_unlimited(document_policy(d->source, d->authored, ID));
    request->document.publishing = d->graph.result;
}

/* That graph, and what its calls make. */
static litryn_document_semantics *evaluated(document *d, litryn_document_request *request)
{
    graph_built(d, request);
    litryn_document_semantics *held = NULL;
    CHECK(litryn_document_semantics_collect(litryn_allocator_system(), request, NULL, &held) ==
              LITRYN_OK &&
          held);
    return held;
}

typedef struct named
{
    litryn_semantic_made made;
    litryn_semantic_kind kind;
    char title[32], label[16];
} named;

/* The entries calls made, each found by its name and the others by their nodes; how many. */
static size_t names_of(const litryn_semantic_index *x, named *out)
{
    size_t count = 0;
    for (size_t i = 0; i < litryn_semantic_count(x); ++i)
    {
        const litryn_semantic_entry *e = litryn_semantic_at(x, i);
        if (!e->generated)
        {
            CHECK(litryn_semantic_find_node(x, e->node) == e);
            continue;
        }
        CHECK(count < ENTRIES && !litryn_authored_handle_is_valid(e->node) &&
              litryn_authored_handle_is_valid(e->made.call) &&
              litryn_semantic_find_generated(x, e->made) == e);
        named *n = &out[count++];
        *n = (named){.made = e->made, .kind = e->kind};
        snprintf(n->title, sizeof(n->title), "%s", e->title ? e->title : "");
        snprintf(n->label, sizeof(n->label), "%s", e->label ? e->label : "");
    }
    return count;
}

/* Realizes the story, where each of the `count` entries calls made is found by the name of the one
 * node that shows it, a note's its mark: which of the story's nodes shows the one with this id. */
static size_t shown_at(litryn_document_request request, const litryn_semantic_index *x,
                       size_t count, const char *id)
{
    request.document.semantics = x;
    litryn_document_report report;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK &&
          report.outcome == LITRYN_DOCUMENT_EVALUATED && report.result);
    const litryn_content_realization *r = litryn_document_realization(report.result);
    litryn_text_itemization_view items;
    CHECK(litryn_text_itemization_get(litryn_content_realization_items(r), &items) == LITRYN_OK);
    size_t at = SIZE_MAX;
    size_t found = 0;
    litryn_content_cursor c = {0};
    for (size_t i = 0; i < litryn_content_realization_occurrence_count(r); ++i)
    {
        const litryn_content_occurrence o = litryn_content_occurrence_at(items.chunks, &c, i);
        CHECK((o.owner.domain == LITRYN_FLOW_GENERATED) ==
              litryn_authored_handle_is_valid(o.made.call));
        const litryn_semantic_entry *e = litryn_semantic_find_generated(x, o.made);
        found += e != NULL;
        at = e && e->label && !strcmp(e->label, id) ? i : at;
    }
    CHECK(found == count);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    return at;
}

/* One edit after another of the text: how many entries its calls make then, how many of them have
 * the name of one before the edit, and how many of these another title. */
static void names_hold(void)
{
    static const struct
    {
        edit edit;
        size_t made, kept, retitled;
        bool moved; /* The equation `eq` is another of the story's nodes. */
    } steps[] = {
        {{"a letter in prose", "First", 5, 0, "x"}, 14, 14, 0, false},
        {{"a paragraph with a call put before all", "Firstx", 0, 0, "A \\noted{new} one.\n\n"},
         16,
         14,
         0,
         true},
        {{"a paragraph before them split", "Firstx words", 6, 1, "\n\n"}, 16, 16, 0, true},
        {{"and joined", "Firstx\n\nwords", 6, 2, " "}, 16, 16, 0, true},
        {{"their own paragraph split", "here, ", 5, 1, "\n\n"}, 16, 16, 0, true},
        {{"and joined", "here,\n\n", 5, 2, " "}, 16, 16, 0, true},
        {{"the first taken out", "A \\noted{new} one.\n\n", 0, WHOLE, ""}, 14, 14, 0, true},
        {{"and put before others", "\\captioned", 0, 0, "A \\noted{new} one.\n\n"},
         16,
         14,
         0,
         false},
        {{"a letter in a call's words", "{One}", 4, 0, "s"}, 16, 16, 1, false},
        {{"a letter in a call in one's words", "{Two}", 4, 0, "s"}, 16, 16, 2, false},
        {{"a call taken out", "\\sec(name: one){Ones}\n\n", 0, WHOLE, ""}, 15, 15, 0, true},
        {{"a note written before those made", "Firstx", 6, 0, "\\footnote{Mine.}"},
         15,
         15,
         0,
         true},
        {{"a letter after them all", "Last", 4, 0, "s"}, 15, 15, 0, false},
    };

    document d;
    document_open(&d, TEXT);
    litryn_document_request request;
    named was[ENTRIES], now[ENTRIES];
    litryn_document_semantics *held = evaluated(&d, &request);
    size_t before = names_of(litryn_document_semantics_index(held), was);
    size_t shown = shown_at(request, litryn_document_semantics_index(held), before, "eq");
    litryn_document_semantics_release(held);
    CHECK(before == 14 && shown != SIZE_MAX);
    for (size_t i = 0; i < sizeof(steps) / sizeof(*steps); ++i)
    {
        litryn_content_splice splice;
        size_t root_child = 0;
        size_t kept = 0;
        size_t retitled = 0;
        CHECK(document_edit(&d, &steps[i].edit, &splice, &root_child) == 1);
        held = evaluated(&d, &request);
        const size_t made = names_of(litryn_document_semantics_index(held), now);
        const size_t at = shown_at(request, litryn_document_semantics_index(held), made, "eq");
        litryn_document_semantics_release(held);
        for (size_t k = 0; k < made; ++k)
        {
            size_t j = 0;
            while (j < before && !litryn_semantic_same_made(now[k].made, was[j].made))
            {
                ++j;
            }
            CHECK(j == before ||
                  (now[k].kind == was[j].kind && !strcmp(now[k].label, was[j].label)));
            kept += j < before;
            retitled += j < before && strcmp(now[k].title, was[j].title);
        }
        if (made != steps[i].made || kept != steps[i].kept || retitled != steps[i].retitled ||
            (at != shown) != steps[i].moved)
        {
            fprintf(stderr, "%s: %zu made, %zu kept, %zu of them retitled, %s\n",
                    steps[i].edit.name, made, kept, retitled, at != shown ? "moved" : "in place");
        }
        CHECK(made == steps[i].made && kept == steps[i].kept && retitled == steps[i].retitled &&
              (at != shown) == steps[i].moved);
        memcpy(was, now, sizeof(was));
        before = made;
        shown = at;
    }
    document_close(&d);
    puts("PASS what a call made keeps its name whatever is put, split, joined or taken out before "
         "the call, and is found by it where the text shows it");
}

/* What a call makes after the endnotes it collects is found by its name too, which one more of them
 * does not change: its two headings and the list between them. */
static void collected_notes_name_nothing_else(void)
{
    static const char text[] =
        "\\command(back, returns: blocks){ return doc.content{"
        "doc.heading{level = 1, id = 'notes', body = 'Notes'}, doc.endnotes(), "
        "doc.heading{level = 1, id = 'after', body = 'After'}} }\n"
        "\\paginate(s){One\\endnote{First.} and two\\endnote{Second.}.\n\n\\back\n\nLast.}\n";
    static const edit another = {"an endnote put in", "two", 0, 0, "more\\endnote{Third.} and "};
    document d;
    document_open(&d, text);
    litryn_document_request request;
    named was[ENTRIES], now[ENTRIES];
    litryn_document_semantics *held = evaluated(&d, &request);
    const litryn_semantic_index *index = litryn_document_semantics_index(held);
    CHECK(names_of(index, was) == 3 && shown_at(request, index, 3, "after") != SIZE_MAX);
    litryn_document_semantics_release(held);
    litryn_content_splice splice;
    size_t root_child = 0;
    CHECK(document_edit(&d, &another, &splice, &root_child) == 1);
    held = evaluated(&d, &request);
    index = litryn_document_semantics_index(held);
    CHECK(names_of(index, now) == 3 && shown_at(request, index, 3, "after") != SIZE_MAX);
    for (size_t k = 0; k < 3; ++k)
    {
        CHECK(litryn_semantic_same_made(now[k].made, was[k].made) &&
              !strcmp(now[k].label, was[k].label));
    }
    litryn_document_semantics_release(held);
    document_close(&d);
    puts("PASS what a call makes after the endnotes it collects is named without them");
}

/* A text whose every kind of record has a call in it or beside it: titles, headings, nested lists,
 * a figure, a table, notes and an endnote nothing collects, references to nothing, options that
 * number wrongly, an id given twice, an empty format, constructs in error, a list too deep. */
#define FORWARDS \
    "\\style(for: \\heading(level: 1), numbering: arabic)\n" \
    "\\style(for: \\figure, numbering: arabic)\n" \
    "\\command(same, takes: inline){ return doc.forward(body) }\n" \
    "\\command(quota, takes: blocks, returns: blocks){ return doc.forward(body) }\n"

#define NESTED(text) "\n\\list{\\item{" text "}}\n"

static const char FORWARDED[] = FORWARDS
    "\\paginate(s){\\title{A \\same{long} title}\n\n\\author{An \\same{author}}\n\n"
    "\\heading(level: 1, id: one){One \\same{word}}\n\n"
    "\\quota{\\heading(level: 2, id: two, numbering: arabic){Two \\emph{and} a half}\n\n"
    "See \\ref(one), \\ref(nowhere) and \\link(two){\\same{it}}.\n\n"
    "\\list(kind: numbered){\\item(id: first){An item \\same{here}\n\n"
    "\\list{\\item{within}\\item{and \\same{more}}}}\\item{\\same{a \\ref(first)}}}}\n\n"
    "\\figure(id: pic){\\caption{A \\same{plate}}}\n\n"
    "\\table(id: tab){\\caption{The \\same{table}}"
    "\\row{\\cell{\\same{a\\footnote{In a cell.}}}\\cell{b}}}\n\n"
    "Words\\footnote{A \\same{\\strong{} b} note, \\ref(eq).} and"
    "\\endnote{An \\same{end} note with \\ref(one).}\n\n\\equation(id: eq){x = y}\n\n"
    "\\endnotes\n\nAnother\\endnote{Never \\same{seen \\ref(tab)}.} one.\n\n"
    "\\heading(level: 1, id: d)\n\n\\heading(level: 1, id: one){Again}\n\n"
    "Errors \\same{in} \\footnote(style: ){B \\same{and} \\ref(gone)} "
    "and \\footnote{C} and \\ref(a, ).\n\n"
    "\\heading(level: 2, numbering: \"{q}\"){Bad \\same{format}}\n\n" NESTED(
        NESTED(NESTED(NESTED(NESTED(NESTED(NESTED(
            NESTED("Eight \\same{deep}\n\\list{\\item{nine}}")))))))) "\n\n"
                                                                      "Last \\same{words}.}\n";

/* `text` with every call of the two commands made the native format of as many letters, which shows
 * its body as they do. */
static char *written_plainly(const char *text)
{
    char *plain = malloc(strlen(text) + 1);
    CHECK(plain);
    strcpy(plain, text);
    for (char *at = plain; (at = strstr(at, "\\same{")) != NULL;)
    {
        memcpy(at, "\\emph{", 6);
    }
    for (char *at = plain; (at = strstr(at, "\\quota{")) != NULL;)
    {
        memcpy(at, "\\quote{", 7);
    }
    return plain;
}

/* `count` items, each with its number and a call that shows its body, after what `text` holds. */
static void called_items(char *text, size_t room, const char *word, size_t count)
{
    size_t n = strlen(text);
    for (size_t i = 1; i <= count; ++i)
    {
        n += (size_t)snprintf(text + n, room - n, "\\item{%s %02zu \\same{said}.}\n", word, i);
        CHECK(n < room);
    }
}

/* That text with lists more, long enough to be read in parts: a numbered one with a list in an item
 * and one in a block. */
static void forwarded_lists(char *text, size_t room)
{
    const char *last = strstr(FORWARDED, "\n\nLast \\same{words}");
    CHECK(last && room > sizeof(FORWARDED));
    memcpy(text, FORWARDED, (size_t)(last - FORWARDED));
    text[last - FORWARDED] = 0;
    strcat(text, "\n\n\\list(kind: numbered, start: 5){\n");
    called_items(text, room, "Entry", 12);
    strcat(text, "\\item(id: late){Later \\same{and \\ref(first)}\n\n"
                 "\\list{\\item{\\same{in}}\\item{it\\footnote{\\same{Noted}.}}}}\n"
                 "\\item{Ends\\endnote{\\same{It} lists\n\n\\list{\\item{\\same{one}}}} \\same{so}."
                 "\n\n\\endnotes}\n");
    called_items(text, room, "After", 12);
    strcat(text, "}\n\n\\block{\\list(numbering: roman){\n");
    called_items(text, room, "Point", 24);
    strcat(text, "}\n\nSee \\same{\\ref(late)}.}");
    CHECK(strlen(text) + strlen(last) < room);
    strcat(text, last);
}

/* A command that shows its body as it is changes nothing an index lists: the evaluated index of a
 * text with such calls is the graph's own of the text written without them. */
static void a_forwarded_body_lists_as_written(const char *text)
{
    document d;
    document plainly;
    litryn_document_request request;
    char *plain = written_plainly(text);
    document_open(&d, text);
    document_open(&plainly, plain);
    const litryn_semantic_index *as_written = litryn_publishing_semantics(plainly.graph.result);
    CHECK(!as_written->calls && litryn_publishing_semantics(d.graph.result)->calls);
    litryn_document_semantics *held = evaluated(&d, &request);
    listing_equal(litryn_document_semantics_index(held), as_written);
    /* The records it compared: every kind of entry, and what is wrong with the text. */
    unsigned kinds = 0;
    for (size_t i = 0; i < litryn_semantic_count(as_written); ++i)
    {
        kinds |= 1u << litryn_semantic_at(as_written, i)->kind;
    }
    const unsigned all = 1u << LITRYN_SEMANTIC_HEADING | 1u << LITRYN_SEMANTIC_FIGURE |
                         1u << LITRYN_SEMANTIC_TABLE | 1u << LITRYN_SEMANTIC_CAPTION |
                         1u << LITRYN_SEMANTIC_ITEM | 1u << LITRYN_SEMANTIC_NOTE |
                         1u << LITRYN_SEMANTIC_EQUATION | 1u << LITRYN_SEMANTIC_ENDNOTES;
    CHECK((kinds & all) == all && as_written->title[0] && as_written->authors[0]);
    CHECK(litryn_semantic_issue_count(as_written) >= 6);

    /* It outlives the graph, and no allocation failing leaves part of it. */
    litryn_publishing_report_destroy(&d.graph);
    listing_equal(litryn_document_semantics_index(held), as_written);
    litryn_document_semantics_release(held);
    held = evaluated(&d, &request);
    litryn_document_semantics_release(held);
    test_allocator_state memory = {0};
    CHECK(litryn_document_semantics_collect(test_allocator_make(&memory), &request, NULL, &held) ==
              LITRYN_OK &&
          held);
    const size_t attempts = memory.attempts;
    litryn_document_semantics_release(held);
    CHECK(!memory.live_count && !memory.metadata_error);
    for (size_t fail = 1; fail <= attempts; fail += 1 + attempts / 300)
    {
        memory = (test_allocator_state){.fail_on_attempt = fail};
        held = NULL;
        CHECK(litryn_document_semantics_collect(test_allocator_make(&memory), &request, NULL,
                                                &held) == LITRYN_ERROR_OUT_OF_MEMORY &&
              !held && !memory.live_count && !memory.metadata_error);
    }
    document_close(&d);
    document_close(&plainly);
    free(plain);
    puts("PASS a command that shows its body as it is lists what the text lists without it");
}

/* `text` written after what `out` has, between `before` and `after`; nothing for an empty one. */
static void said(litryn_vector *out, const char *before, const char *text, const char *after)
{
    const char *const parts[] = {before, text, after};
    for (size_t i = 0; text[0] && i < 3; ++i)
    {
        CHECK(litryn_vector_append(out, parts[i], strlen(parts[i])) == LITRYN_OK);
    }
}

static void said_number(litryn_vector *out, const char *before, size_t number)
{
    char text[32];
    snprintf(text, sizeof(text), "%zu", number);
    said(out, before, text, "");
}

/* What an index lists, spelled: each entry's kind, number, id and title, `*` before what a call
 * made, and which entry it is in; the references; the issues; the title and the authors. */
static void spelled(const litryn_semantic_index *x, litryn_vector *out)
{
    static const char *const kinds[] = {
        [LITRYN_SEMANTIC_HEADING] = "heading",   [LITRYN_SEMANTIC_FIGURE] = "figure",
        [LITRYN_SEMANTIC_TABLE] = "table",       [LITRYN_SEMANTIC_CAPTION] = "caption",
        [LITRYN_SEMANTIC_ITEM] = "item",         [LITRYN_SEMANTIC_NOTE] = "note",
        [LITRYN_SEMANTIC_EQUATION] = "equation", [LITRYN_SEMANTIC_ENDNOTES] = "endnotes",
    };
    for (size_t i = 0; i < litryn_semantic_count(x); ++i)
    {
        const litryn_semantic_entry *e = litryn_semantic_at(x, i);
        const size_t owner = owner_place(x, e);
        said(out, "", i ? "; " : "", "");
        said(out, "", e->generated ? "*" : "", "");
        said(out, "", kinds[e->kind], "");
        said(out, " ", label_of(x, e), "");
        said(out, " #", e->label, "");
        said(out, " '", e->title, "'");
        if (owner != SIZE_MAX)
        {
            said_number(out, " in ", owner);
        }
    }
    litryn_semantic_records_cursor at = {0};
    for (const litryn_semantic_reference *r; (r = litryn_semantic_next_reference(x, &at)) != NULL;)
    {
        said(out, "", r->generated ? "; *> " : "; > ", r->label);
    }
    at = (litryn_semantic_records_cursor){0};
    for (size_t i = 0; i < litryn_semantic_issue_count(x); ++i)
    {
        const litryn_semantic_issue issue = litryn_semantic_issue_at(x, &at, i);
        said_number(out, "; ! ", 2000u + (unsigned)issue.kind);
        said(out, " ", issue.label, "");
    }
    said(out, "; title '", x->title, "'");
    said(out, "; by '", x->authors, "'");
    CHECK(litryn_vector_append(out, "", 1) == LITRYN_OK);
}

#define DEEP(text) \
    "\\strong{\\emph{\\strong{\\emph{\\strong{\\emph{\\strong{\\emph{" text "}}}}}}}}"

/* Where output puts what a text is written with, and what its calls make, an index has it. */
static void an_index_lists_what_shows(void)
{
    static const struct
    {
        const char *name, *text, *listed;
    } cases[] = {
        {"a body shown twice: what it is written with once, its note's body with either mark",
         "\\command(again, takes: blocks, returns: blocks){\n"
         "  return doc.content{doc.forward(body), doc.forward(body)}\n}\n"
         "\\paginate(s){\\again{\\heading(level: 1){Once}\n\n"
         "A note\\footnote{Of \\ref(there, show: title).}.}\n\n"
         "\\heading(level: 1, id: there){There}}\n",
         "heading 'Once'; note 1; heading #there 'There'; > there"},
        {"a body left out: nothing in it",
         "\\command(gone, takes: inline){ return 'instead' }\n"
         "\\paginate(s){A \\gone{word\\footnote{N} of \\ref(nowhere)} here"
         "\\footnote{B} and \\ref(missing).}\n",
         "note 1; > missing; ! 2001 missing"},
        {"notes collected where a call collects them",
         "\\command(collect, returns: blocks){ return doc.endnotes() }\n"
         "\\paginate(s){One\\endnote{It has \\equation(id: first){x}}.\n\n\\collect\n\n"
         "\\equation(id: second){y}\n\nTwo\\endnote{\\equation(id: third){z}}.\n\n\\endnotes}\n",
         "note 1; *endnotes; equation #first; equation #second; note 2; endnotes; "
         "equation #third"},
        {"a call in text too deep to read, and one in a construct in error",
         COMMANDS "\\paginate(s){" DEEP(
             DEEP(DEEP("a \\noted{deep} note"))) ".\n\n"
                                                 "Then \\footnote(style: ){one in error, with "
                                                 "\\noted{a call}} and"
                                                 "\\footnote{B}.}\n",
         "*note 1; *note 2; note 3; note 4"},
        {"a call in a list, beside its items",
         COMMANDS "\\paginate(s){\\list(kind: numbered){\\item{a}\n"
                  "\\sec(name: here){In a list}\n\\item{b}}}\n",
         "item 1.; *heading 1 #here 'T In a list'; item 2.; *> here"},
        {"a title and an author with calls in them, which are read as they are written",
         "\\command(own, takes: inline){ return doc.content{'My ', doc.forward(body)} }\n"
         "\\paginate(s){\\title{A \\own{title}}\n\n\\author{B \\own{author}}}\n",
         "; title 'A title'; by 'B author'"},
        {"titles on two lines, written and made, whose words stay apart",
         "\\command(made, returns: blocks){\n"
         "  return doc.heading{level = 1, body = doc.content{'Three', doc.newline(), 'Four',\n"
         "      doc.space(), doc.tab(), 'Five', doc.space('thin'), 'Six', doc.newline()}}\n}\n"
         "\\paginate(s){\\title{A\\newline()B\\newline C}\n\n\\author{Ann\\newline  Bell}\n\n"
         "\\heading{One\\newline()Two\\newline()}\n\n\\made}\n",
         "heading 'One Two'; *heading 'Three Four Five\u2009Six'; title 'A B C'; by 'Ann Bell'"},
        {"titles holding characters that end a line and what is no text, written and made",
         "\\command(made, returns: blocks){\n"
         "  return doc.heading{level = 1, body = 'Three\\226\\128\\169Four\\1'}\n}\n"
         "\\paginate(s){\\title{A\xc2\x85"
         "B}\n\n\\heading{One\xe2\x80\xa8Two\x01\xff}\n\n\\made}\n",
         "heading 'One Two\xef\xbf\xbd'; *heading 'Three Four\xef\xbf\xbd'; title 'A B'"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        document d;
        litryn_document_request request;
        document_open(&d, cases[i].text);
        litryn_document_semantics *held = evaluated(&d, &request);
        litryn_vector listed;
        CHECK(litryn_vector_init(&listed, litryn_allocator_system(), 1, 1) == LITRYN_OK);
        spelled(litryn_document_semantics_index(held), &listed);
        if (strcmp(listed.data, cases[i].listed))
        {
            fprintf(stderr, "%s:\n  %s\n", cases[i].name, (const char *)listed.data);
        }
        CHECK(!strcmp(listed.data, cases[i].listed));
        litryn_vector_destroy(&listed);
        litryn_document_semantics_release(held);
        document_close(&d);
    }
    puts("PASS an index lists what shows, where it shows, whatever a call does with its body");
}

/* The pictures calls drew, for the graph to be read with: each spelling's rows together, one for
 * each call that drew it, by their places, whichever item or note the calls stand in, the
 * spellings in the order they are first drawn; the rows of one share its bytes, and each row's
 * call names it by its number. */
static void pictures_stand_at_their_calls(void)
{
    static const edit put = {"a call before them all", "First", 0, 0, "A \\mark first.\n\n"};
    static const char *const drawn[] = {"\\ellipse(height: 1mm, width: 1mm)",
                                        "\\rectangle(height: 3mm, width: 4mm)"};

    static const struct
    {
        size_t drawn;
        const char *call;
    } rows[][6] = {
        {{1, "\\plate}"}, {1, "\\mark h"}, {1, "\\plate\n"}, {0, "\\noted}"}, {0, "\\noted l"}},
        {{1, "\\mark f"},
         {1, "\\plate}"},
         {1, "\\mark h"},
         {1, "\\plate\n"},
         {0, "\\noted}"},
         {0, "\\noted l"}},
    };

    document d;
    litryn_document_request request;
    document_open(&d, FORWARDS
                  "\\command(mark){\n"
                  "  return doc.content{'x ', doc.rectangle{width = 4 * mm, height = 3 * mm}}\n}\n"
                  "\\command(plate, returns: blocks){\n"
                  "  return doc.figure{body = {doc.rectangle{width = 4 * mm, height = 3 * mm},\n"
                  "      doc.caption{body = 'P'}}}\n}\n"
                  "\\command(noted){\n"
                  "  return doc.content{'A', doc.footnote{body = doc.content{'With ',\n"
                  "      doc.ellipse{width = 1 * mm, height = 1 * mm}}}}\n}\n"
                  "\\paginate(s){First words.\n\n\\quota{\\plate}\n\nOf \\same{\\noted} it.\n\n"
                  "A \\mark here.\n\n\\plate\n\nAnd \\noted last.}\n");
    for (size_t round = 0; round < 2; ++round)
    {
        litryn_document_semantics *held = evaluated(&d, &request);
        const litryn_publishing_pictures *p = litryn_document_semantics_pictures(held);
        CHECK(p && p->count == 5 + round);
        for (size_t i = 0; i < p->count; ++i)
        {
            const litryn_publishing_picture *x = &p->items[i];
            const char *const spelling = drawn[rows[round][i].drawn];
            CHECK(x->in_text && x->length == strlen(spelling) &&
                  !memcmp(x->spelling, spelling, x->length));
            CHECK(!i || rows[round][i - 1].drawn != rows[round][i].drawn ||
                  x->spelling == p->items[i - 1].spelling);
            CHECK(x->call.start == place_of(&d, rows[round][i].call) &&
                  x->call.occurrence == i + 1);
        }
        litryn_document_semantics_release(held);
        if (!round)
        {
            litryn_content_splice splice;
            size_t root_child = 0;
            CHECK(document_edit(&d, &put, &splice, &root_child) == 1);
        }
    }
    document_close(&d);
    puts("PASS the pictures calls drew stand in the order they are drawn, at each of the calls");
}

/* `\\ref(\\title)` shows the title of a text with calls as of any other. */
static void a_reference_shows_the_title(void)
{
    document d;
    litryn_document_request request;
    litryn_document_report report;
    document_open(&d, FORWARDS "\\paginate(s){\\title{The \\same{title}}\n\n"
                               "Of \\ref(\\title) and \\same{words}.}\n");
    litryn_document_semantics *held = evaluated(&d, &request);
    request.document.semantics = litryn_document_semantics_index(held);
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK &&
          report.outcome == LITRYN_DOCUMENT_EVALUATED && report.result);
    CHECK(realization_text(litryn_document_realization(report.result), "The title",
                           "Of The title and words."));
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_document_semantics_release(held);
    document_close(&d);
    puts("PASS a reference to the title shows it in a text with calls");
}

/* Each page a text's words show is read and set under one key: a written field's, and each of the
 * two a call makes. It is read at the place of the construct or the call, as is an entry's page by
 * the contents a call makes. */
static void pages_are_set_as_read(void)
{
    const litryn_allocator a = litryn_allocator_system();
    document d;
    litryn_document_request request;
    document_open(&d, "\\command(where){\n"
                      "  return doc.content{doc.page_number(), ' or ', doc.page_number()}\n}\n"
                      "\\command(listed, returns: blocks){\n"
                      "  return doc.contents{page_numbers = true}\n}\n"
                      "\\paginate(s){Set on \\page-number.\n\nThen \\where here.\n\n"
                      "\\heading(level: 1){One}\n\n\\listed\n\n\\heading(level: 1){Two}}\n");

    const struct
    {
        size_t at, paragraph; /* Of the call or the construct; SIZE_MAX for a page of an entry. */
        const char *before;   /* What stands before it in its paragraph. */
    } expected[] = {{place_of(&d, "\\page-number"), 0, "Set on "},
                    {place_of(&d, "\\where here"), 1, "Then "},
                    {place_of(&d, "\\where here"), 1, "Then 1 or "},
                    {place_of(&d, "\\listed\n"), SIZE_MAX, ""},
                    {place_of(&d, "\\listed\n"), SIZE_MAX, ""}};

    litryn_held_text names;
    litryn_vector fields, reads;
    litryn_held_text_init(&names, a);
    CHECK(litryn_vector_init(&fields, a, sizeof(litryn_content_page_field),
                             _Alignof(litryn_content_page_field)) == LITRYN_OK &&
          litryn_vector_init(&reads, a, sizeof(litryn_semantic_page),
                             _Alignof(litryn_semantic_page)) == LITRYN_OK);
    litryn_document_semantics *held = evaluated(&d, &request);
    const litryn_semantic_pages pages = {.reads = &reads, .names = &names};
    request.document.semantics = litryn_document_semantics_index(held);
    request.document.pages = &pages;
    litryn_document_report report;
    CHECK(litryn_document_evaluate(a, &request, &report) == LITRYN_OK &&
          report.outcome == LITRYN_DOCUMENT_EVALUATED && report.result);
    const litryn_content_realization *r = litryn_document_realization(report.result);
    CHECK(litryn_content_realization_page_fields(r, &request.document, &names, &fields) ==
          LITRYN_OK);
    litryn_text_itemization_view items;
    CHECK(litryn_text_itemization_get(litryn_content_realization_items(r), &items) == LITRYN_OK);
    const litryn_content_page_field *field = fields.data;
    const litryn_semantic_page *read = reads.data;
    CHECK(fields.length == 3 && reads.length == sizeof(expected) / sizeof(*expected));
    for (size_t i = 0; i < reads.length; ++i)
    {
        CHECK(read[i].origin.start == expected[i].at);
        if (expected[i].paragraph == SIZE_MAX)
        {
            CHECK(read[i].label[0] == '#');
            continue;
        }
        const size_t before = strlen(expected[i].before);
        const litryn_text_paragraph in = litryn_text_paragraph_get(&items, field[i].paragraph);
        CHECK(!strcmp(field[i].key, read[i].label) &&
              (!i || strcmp(read[i].label, read[i - 1].label)));
        CHECK(field[i].paragraph == expected[i].paragraph &&
              field[i].logical_start == in.logical_start + before &&
              text_reads(&items, in.logical_start, expected[i].before, before));
    }
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_document_semantics_release(held);
    litryn_vector_destroy(&fields);
    litryn_vector_destroy(&reads);
    litryn_held_text_destroy(&names);
    document_close(&d);
    puts("PASS each page a text's words show is set under the key they read it by, at its call");
}

/* A text of two stories whose calls read a shared value, a helper and a style. */
static const char EDITED[] = COMMANDS FORWARDS
    "\\let(wide: 2in)\n"
    "\\lua{function loud(s) return s .. '!' end}\n"
    "\\command(say, inputs: (w: length), returns: blocks){\n"
    "  return doc.heading{level = 1, body = loud(w > 3 * inch and 'far' or 'near')}\n"
    "}\n"
    "\\page(p, width: 8in, height: 10in){\\frame(f, x: 1in, y: 1in, width: 3in, height: 3in)}\n"
    "\\page(q, width: 8in, height: 10in){\\frame(g, x: 1in, y: 1in, width: 3in, height: 3in)\n"
    "  \\frame(h, x: 1in, y: 5in, width: 3in, height: 3in)}\n"
    "\\story(side, through: f){Beside \\noted{it}.\n\nAnd more.}\n"
    "\\story(after, through: g){\\heading(level: 1){After}\n\nWith \\same{words}.}\n"
    "\\paginate(s){First words.\n\n\\sec(name: one){One}\n\n"
    "A \\noted{word} here, \\noted{other} there.\n\nPlain words\\endnote{An end.} between.\n\n"
    "\\twice{\\heading(level: 2){Within}\n\n\\sec(name: two){Two}}\n\n\\say(w: wide)\n\n"
    "\\heading(level: 1){Last of all}\n\nLast words.}\n";

enum
{
    ALL = 1000,
    WITH_NEXT /* The next edit is made before anything is collected. */
};

/* What the index of `now` states changed since that of `held` is what did, where it was made from
 * it: which elements, written or made by a call, and which ids. */
static bool states_what_changed(const litryn_document_semantics *now,
                                const litryn_document_semantics *held)
{
    const litryn_semantic_index *x = litryn_document_semantics_index(now);
    const litryn_semantic_index *was = litryn_document_semantics_index(held);
    litryn_semantic_changes changes;
    CHECK(litryn_semantic_changes_init(&changes, litryn_allocator_system()) == LITRYN_OK);
    CHECK(litryn_semantic_changes_state(&changes, x, was->numbers, 1) == LITRYN_OK);
    const bool stated = changes.stated;
    kept_entries before = entries_keep(was), after = entries_keep(x);
    if (stated)
    {
        changes_exact(&changes, &before, &after);
    }
    read_same_told(was->numbers, &before, x, &after, stated);
    entries_drop(&before);
    entries_drop(&after);
    litryn_semantic_changes_destroy(&changes);
    return stated;
}

/* Whether two indexes read the same texts in the same order. */
static bool same_stories(const litryn_semantic_index *x, const litryn_semantic_index *y)
{
    const litryn_semantic_story *a = x->stories.data;
    const litryn_semantic_story *b = y->stories.data;
    bool same = x->stories.length == y->stories.length;
    for (size_t i = 0; same && i < x->stories.length; ++i)
    {
        same = a[i].body.index == b[i].body.index;
    }
    return same;
}

/* An edit, and how many calls are run for it. */
typedef struct call_step
{
    edit edit;
    size_t calls;
} call_step;

/* One edit after another, each collected from what was collected before it, `held` first, and from
 * nothing: the two say the same, the first ran the calls of what the edit touched, and it states
 * what it changed unless it ran them all or the texts are others. What is collected last. */
static litryn_document_semantics *steps_taken(document *d, litryn_document_request *request,
                                              litryn_document_semantics *held,
                                              const call_step *steps, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        litryn_content_splice splice;
        size_t root_child = 0;
        (void)document_edit(d, &steps[i].edit, &splice, &root_child);
        if (steps[i].calls == WITH_NEXT)
        {
            continue;
        }
        litryn_document_semantics *cold = evaluated(d, request);
        litryn_document_semantics *now = NULL;
        CHECK(litryn_document_semantics_collect(litryn_allocator_system(), request, held, &now) ==
                  LITRYN_OK &&
              now);
        const size_t all = litryn_document_semantics_calls(cold);
        const size_t ran = litryn_document_semantics_calls(now);
        const size_t asked = steps[i].calls == ALL ? all : steps[i].calls;
        if (ran != asked || !litryn_document_semantics_equal(now, cold))
        {
            fprintf(stderr, "%s: %zu calls run of %zu, %s\n", steps[i].edit.name, ran, all,
                    litryn_document_semantics_equal(now, cold) ? "the same" : "another index");
        }
        CHECK(ran == asked && litryn_document_semantics_equal(now, cold));
        index_equal(litryn_document_semantics_index(now), litryn_document_semantics_index(cold));
        CHECK(states_what_changed(now, held) ==
              (steps[i].calls != ALL && same_stories(litryn_document_semantics_index(now),
                                                     litryn_document_semantics_index(held))));
        litryn_document_semantics_release(held);
        litryn_document_semantics_release(cold);
        held = now;
    }
    return held;
}

static void an_edit_runs_its_own_calls(void)
{
    static const call_step steps[] = {
        {{"a letter in prose", "First", 5, 0, "x"}, 0},
        {{"a letter beside two calls", " here,", 5, 0, "x"}, 2},
        {{"a letter in a call's words", "{One}", 4, 0, "s"}, 1},
        {{"a letter in the first note's words", "{word}", 5, 0, "s"}, WITH_NEXT},
        {{"and a paragraph put after all", "Last words.", 11, 0, "\n\nMore."}, 2},
        {{"and taken out", "\n\nMore.", 0, WHOLE, ""}, 0},
        {{"a call whose note holds an equation", "Plain", 0, 0, "\\deep\n\n"}, 1},
        {{"it written otherwise", "\\deep\n\n", 5, 0, "()"}, WITH_NEXT},
        {{"and an equation put after all", "Last words.", 11, 0, "\n\n\\equation(last){z}"}, 1},
        {{"that taken out", "\n\n\\equation(last){z}", 0, WHOLE, ""}, 0},
        {{"and the call", "\\deep()\n\n", 0, WHOLE, ""}, 0},
        {{"a paragraph split", "Firstx words", 6, 1, "\n\n"}, 0},
        {{"one with calls split", "herex, ", 6, 1, "\n\n"}, 2},
        {{"and joined", "herex,\n\n", 6, 2, " "}, 2},
        {{"a call written in prose", "words.\n\n\\sec", 0, 0, "\\noted{new} "}, 1},
        {{"and taken out", "\\noted{new} ", 0, WHOLE, ""}, 0},
        {{"a paragraph with a call put before others", "Plain", 0, 0, "Of \\noted{more}.\n\n"}, 1},
        {{"and taken out", "Of \\noted{more}.\n\n", 0, WHOLE, ""}, 0},
        {{"two paragraphs put", "Firstx", 0, 0, "One \\noted{more}.\n\nTwo.\n\n"}, WITH_NEXT},
        {{"and a call after them", "between.", 7, 0, " \\noted{it}"}, 2},
        {{"those taken out", "One \\noted{more}.\n\nTwo.\n\n", 0, WHOLE, ""}, WITH_NEXT},
        {{"and the call after them", "between \\noted{it}", 7, 11, ""}, 0},
        {{"an id a call gave given again", "\\heading(level: 1){Last", 17, 0, ", id: one"}, 0},
        {{"the endnotes collected", "Last words.", 11, 0, "\n\n\\endnotes"}, 0},
        {{"an endnote more", "Plain words", 11, 0, "\\endnote{Another.}"}, 0},
        {{"a footnote that refers", "Plain", 5, 0, "\\footnote{At \\ref(one).}"}, 0},
        {{"an endnote that does put beside it", "Plain", 5, 0, "\\endnote{Of \\ref(two).}"}, 0},
        {{"both taken out", "\\endnote{Of \\ref(two).}\\footnote{At \\ref(one).}", 0, WHOLE, ""},
         0},
        {{"the endnotes not collected", "\n\n\\endnotes", 0, WHOLE, ""}, 0},
        {{"a figure of a kind", "Last words.", 11, 0,
          "\n\n\\figure(kind: plate){\\caption{A plate}}"},
         0},
        {{"a letter in another story", "Beside", 6, 0, "s"}, 1},
        {{"its plain paragraph split", "And more.", 3, 1, "\n\n"}, 0},
        {{"a heading before one in another", "\\heading(level: 1){After}", 0, 0,
          "\\heading(level: 1){Before}\n\n"},
         0},
        {{"a page narrower", "\\page(p, width: 8in", 16, 1, "7"}, 0},
        {{"a story set after another", "through: f", 9, 1, "h"}, 0},
        {{"and before it", "through: h", 9, 1, "f"}, 0},
        {{"a frame with text of its own", "height: 3in)}\n\\page(q", 12, 0,
          "\\frame(n, x: 5in, y: 1in, width: 2in, height: 3in){New \\noted{text}.}"},
         1},
        {{"a value an argument names", "wide: 2in", 6, 1, "4"}, ALL},
        {{"a helper", ".. '!'", 4, 1, "?"}, ALL},
        {{"a command", "'more'", 1, 0, "no "}, ALL},
        {{"a style", "numbering: arabic)", 11, 6, "roman"}, ALL},
        {{"a story in place of a style", "\\style(for: \\figure, numbering: arabic)", 0, WHOLE,
          "\\story(more, through: h){More.}"},
         ALL},
        {{"a declaration put after all", "{A plate}}}\n", 12, 0, "\\let(late: 1in)\n"}, ALL},
        {{"a story put before one", "\\paginate(s){", 0, 0,
          "\\story(end, through: []){An \\noted{end}.}\n"},
         1},
        {{"and taken out", "\\story(end, through: []){An \\noted{end}.}\n", 0, WHOLE, ""}, 0},
        {{"a story taken out", "\\story(side, through: f){Besides \\noted{it}.\n\nAnd\n\nmore.}\n",
          0, WHOLE, ""},
         WITH_NEXT},
        {{"and one put there", "\\story(after, through: g)", 0, 0,
          "\\story(other, through: f){\\heading(level: 1){Other} \\noted{this}.}\n"},
         1},
        {{"two stories put before others", "\\story(after, through: g)", 0, 0,
          "\\story(one, through: []){One.}\n\\story(two, through: []){Two.}\n"},
         WITH_NEXT},
        {{"and a declaration", "\\paginate(s){", 0, 0, "\\let(last: 2in)\n"}, ALL},
        {{"a letter in prose after all", "Firstx", 6, 0, "y"}, 0},
    };

    document d;
    document_open(&d, EDITED);
    litryn_document_request request;
    const litryn_allocator a = litryn_allocator_system();
    litryn_document_semantics *held = evaluated(&d, &request);
    CHECK(litryn_document_semantics_calls(held) == 8);
    held = steps_taken(&d, &request, held, steps, sizeof(steps) / sizeof(*steps));

    /* Nothing is taken where a total of the document's is limited, or the trust another. */
    litryn_document_semantics *again = NULL;
    const size_t all = 9;
    CHECK(litryn_document_semantics_collect(a, &request, held, &again) == LITRYN_OK && again &&
          !litryn_document_semantics_calls(again));
    litryn_document_semantics_release(again);
    litryn_document_request other = request;
    other.limits.table_entries = SIZE_MAX - 1;
    CHECK(litryn_document_semantics_collect(a, &other, held, &again) == LITRYN_OK && again &&
          litryn_document_semantics_calls(again) == all);
    litryn_document_semantics_release(again);
    other = request;
    other.untrusted = true;
    CHECK(litryn_document_semantics_collect(a, &other, held, &again) == LITRYN_OK && again);
    litryn_document_semantics *untrusted = NULL;
    CHECK(litryn_document_semantics_collect(a, &other, NULL, &untrusted) == LITRYN_OK &&
          untrusted && litryn_document_semantics_equal(again, untrusted));
    litryn_document_semantics_release(again);
    litryn_document_semantics_release(untrusted);

    /* A collection that fails leaves the last as it was. */
    static const edit beside = {"a letter beside two calls", " herex", 6, 0, "y"};
    litryn_content_splice splice;
    size_t root_child = 0;
    CHECK(document_edit(&d, &beside, &splice, &root_child) == 1);
    litryn_document_semantics *cold = evaluated(&d, &request);
    test_allocator_state memory = {0};
    CHECK(litryn_document_semantics_collect(test_allocator_make(&memory), &request, held, &again) ==
              LITRYN_OK &&
          again);
    const size_t attempts = memory.attempts; /* Comparing allocates too. */
    CHECK(litryn_document_semantics_equal(again, cold));
    litryn_document_semantics_release(again);
    CHECK(!memory.live_count && !memory.metadata_error);
    for (size_t fail = 1; fail <= attempts; fail += 1 + attempts / 500)
    {
        memory = (test_allocator_state){.fail_on_attempt = fail};
        again = NULL;
        CHECK(litryn_document_semantics_collect(test_allocator_make(&memory), &request, held,
                                                &again) == LITRYN_ERROR_OUT_OF_MEMORY &&
              !again && !memory.live_count && !memory.metadata_error);
    }
    CHECK(litryn_document_semantics_collect(a, &request, held, &again) == LITRYN_OK && again &&
          litryn_document_semantics_calls(again) == 2 &&
          litryn_document_semantics_equal(again, cold));
    litryn_document_semantics_release(again);
    litryn_document_semantics_release(cold);
    litryn_document_semantics_release(held);
    document_close(&d);
    puts("PASS an edit runs the calls of what it touched, and lists what running every one does");
}

/* A text of lists long enough to be read in parts, a numbered one and one in a block, with calls in
 * their items: what they show is numbered by the list it stands in, a call makes a list in an item
 * and one between two, and an edit runs those of its own item alone. */
static void calls_in_long_lists(void)
{
    static const call_step steps[] = {
        {{"a letter in an item", "Entry 03", 5, 0, "x"}, 1},
        {{"an item split", "Entryx 03 ", 9, 1, "}\n\\item{"}, 1},
        {{"an item more", "\\item{Entry 06", 0, 0, "\\item{New \\noted{one}.}\n"}, 1},
        {{"an item without a call", "\\item{Entry 08", 0, 0, "\\item{Plain.}\n"}, 0},
        {{"a letter in it", "Plain.", 5, 0, "s"}, 0},
        {{"the first of the two gone", "\\item{New \\noted{one}.}\n", 0, WHOLE, ""}, 0},
        {{"the list started elsewhere", "kind: numbered", 14, 0, ", start: 4"}, 0},
        {{"the paragraph before the list gone", "Before.\n\n", 0, WHOLE, ""}, 0},
        {{"a heading before it", "\\list(kind: numbered, start", 0, 0, "\\sec(name: top){Top}\n\n"},
         1},
        {{"a letter in a list a call makes", "Made", 4, 0, "y"}, 1},
        {{"an item more in it", "\\item{Madey", 0, 0, "\\item{Else}"}, 1},
        {{"a letter in an item in the block", "Point 11", 5, 0, "z"}, 1},
        {{"a letter in the block's own words", "Opening", 7, 0, "s"}, 0},
        {{"those words gone", "Openings \\same{words}.\n\n", 0, WHOLE, ""}, 0},
        {{"the block's list numbered", "\\list{\n\\item{Point", 5, 0, "(kind: numbered)"}, 0},
        {{"the first list bulleted", "kind: numbered, start", 6, 8, "bulleted"}, 0},
        {{"an item more in the block's", "\\item{Point 04", 0, 0, "\\item{A \\noted{point}.}\n"},
         1},
        {{"a letter after all", "Last", 4, 0, "s"}, 1},
    };
    char text[8192] = COMMANDS FORWARDS "\\paginate(s){\nBefore.\n\n\\list(kind: numbered){\n";
    called_items(text, sizeof(text), "Entry", 12);
    strcat(text, "\\twice{\\list(kind: numbered){\\item{Made}\\item{Then}}}\n"
                 "\\item{With\n\n\\quota{\\list(kind: numbered){\\item{a}\\item{b \\same{c}}}}}\n");
    called_items(text, sizeof(text), "Later", 12);
    strcat(text, "}\n\n\\block{\nOpening \\same{words}.\n\n");
    for (size_t i = 0; i < 24; ++i)
    {
        strcat(text, "Plain \\emph{words}.\n\n"); /* The block is long beside its list too. */
    }
    strcat(text, "\\list{\n");
    called_items(text, sizeof(text), "Point", 24);
    strcat(text, "}\n\nClosing \\noted{words}.}\n\nLast \\same{words}.}\n");

    document d;
    litryn_document_request request;
    document_open(&d, text);
    litryn_document_semantics *held = evaluated(&d, &request);
    held = steps_taken(&d, &request, held, steps, sizeof(steps) / sizeof(*steps));
    litryn_document_semantics_release(held);
    document_close(&d);
    puts("PASS a call in a long list's item is run for that item, whatever the list holds");
}

/* Calls of two commands that for some arguments never end, in two texts. */
static const char ENDLESS[] =
    "\\command(spin, inputs: (n: 0)){ while n > 1 do end return 'spun ' .. n }\n"
    "\\command(whirl, inputs: (n: 0)){ while n > 1 do end return 'whirled ' .. n }\n"
    "\\paginate(s){First \\spin(n: 1) words.\n\nHere \\whirl(n: 1) and \\spin(n: 2) stand.\n\n"
    "Then \\spin(n: 3), \\spin(n: 1) and \\whirl(n: 1).\n\nPlain words.\n\n"
    "Last \\spin(n: 1) of all.}\n"
    "\\paginate(t){Another \\spin(n: 4).}\n";

/* The calls of a collection not run to their end are `standing` many: those `told`, NULL for none,
 * each where it is first written, for the limit they met, and the others with no problem. */
static void stopped_at(const document *d, const litryn_document_semantics *held,
                       const char *const told[2], size_t standing)
{
    const litryn_content_stand_ins none = {0};
    const litryn_content_stand_ins *in = litryn_document_semantics_stopped(held);
    CHECK(!in == !standing);
    in = in ? in : &none;
    size_t met = 0;
    for (size_t i = 0; i < in->count; ++i)
    {
        const litryn_content_issue *issue = &in->items[i].issue;
        CHECK(!i || in->items[i - 1].call.index < in->items[i].call.index);
        met += !in->items[i].listed;
        CHECK(in->items[i].listed ||
              (issue->code == LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                                  (unsigned)LITRYN_PUBLISHING_HINT_LUA_LIMIT &&
               strstr(issue->label, "ran for more steps than a call may take")));
    }
    size_t asked = 0;
    for (size_t k = 0; k < 2 && told[k]; ++k, ++asked)
    {
        const size_t at = place_of(d, told[k]);
        size_t i = 0;
        while (i < in->count && (in->items[i].listed || in->items[i].issue.origin.start != at))
        {
            ++i;
        }
        CHECK(i < in->count && in->items[i].issue.origin.length == strlen(told[k]));
    }
    if (in->count != standing || met != asked)
    {
        fprintf(stderr, "%zu calls stand, %zu of them told\n", in->count, met);
    }
    CHECK(in->count == standing && met == asked);
}

/* One edit after another of the calls no more of which are run after one met a limit, and of what
 * stands beside them: a collection from the last runs what the edit touched, never a call that
 * stands and is not touched, and where another call is the first of its command to meet a limit,
 * every call again. What stands is what a collection from nothing says. */
static void a_limit_is_met_once(void)
{
    static const struct
    {
        edit edit;
        size_t runs;
        const char *told[2];
        size_t standing;
        bool others; /* Other calls than the edit touched stand, or stand otherwise. */
    } steps[] = {
        {{"a letter in prose", "Plain", 5, 0, "x"}, 0, {"\\spin(n: 2)"}, 5, false},
        {{"a letter beside the call told", " stand", 6, 0, "s"}, 1, {"\\spin(n: 2)"}, 5, false},
        {{"a letter beside calls not run", "Then", 4, 0, "x"}, 1, {"\\spin(n: 2)"}, 5, false},
        {{"a letter beside a call before", "First", 5, 0, "x"}, 1, {"\\spin(n: 2)"}, 5, false},
        {{"another argument of the one told", "(n: 2)", 4, 1, "5"}, 2, {"\\spin(n: 5)"}, 5, false},
        {{"another of one not run", "(n: 3)", 4, 1, "6"}, 1, {"\\spin(n: 5)"}, 5, false},
        {{"one for which it ends", "(n: 5)", 4, 1, "0"}, 2 + 5, {"\\spin(n: 6)"}, 4, true},
        {{"one put before all", "Firstx", 0, 0, "\\spin(n: 7) "}, 1 + 3, {"\\spin(n: 7)"}, 7, true},
        {{"one that ends put after it", "Firstx", 0, 0, "\\spin(n: 1) "},
         1,
         {"\\spin(n: 7)"},
         8,
         false},
        {{"the first taken out", "\\spin(n: 7) ", 0, WHOLE, ""}, 2 + 6, {"\\spin(n: 6)"}, 4, true},
        {{"its paragraph split before it", "Thenx ", 5, 1, "\n\n"}, 2, {"\\spin(n: 6)"}, 4, false},
        {{"one of the other command", "\\whirl(n: 1)", 10, 1, "8"},
         2 + 5,
         {"\\whirl(n: 8)", "\\spin(n: 6)"},
         6,
         true},
        {{"a letter in prose after all", "Plainx", 6, 0, "y"},
         0,
         {"\\whirl(n: 8)", "\\spin(n: 6)"},
         6,
         false},
        {{"the first command's Lua", "n > 1", 4, 1, "9"}, 8, {"\\whirl(n: 8)"}, 2, true},
        {{"the last call of all", "(n: 4)", 5, 0, "0"},
         1 + 8,
         {"\\whirl(n: 8)", "\\spin(n: 40)"},
         3,
         true},
    };

    document d;
    document_open(&d, ENDLESS);
    litryn_document_request request;
    const litryn_allocator a = litryn_allocator_system();
    litryn_document_semantics *held = evaluated(&d, &request);
    CHECK(litryn_document_semantics_calls(held) == 4);
    stopped_at(&d, held, (const char *const[2]){"\\spin(n: 2)"}, 5);
    for (size_t i = 0; i < sizeof(steps) / sizeof(*steps); ++i)
    {
        litryn_content_splice splice;
        size_t root_child = 0;
        (void)document_edit(&d, &steps[i].edit, &splice, &root_child);
        litryn_document_semantics *cold = evaluated(&d, &request);
        litryn_document_semantics *now = NULL;
        CHECK(litryn_document_semantics_collect(a, &request, held, &now) == LITRYN_OK && now);
        const size_t ran = litryn_document_semantics_calls(now);
        const litryn_u64 since = litryn_document_semantics_stopped(held)->since;
        const bool others = litryn_document_semantics_stopped(now)->since != since;
        if (ran != steps[i].runs || others != steps[i].others)
        {
            fprintf(stderr, "%s: %zu calls run, %s stand\n", steps[i].edit.name, ran,
                    others ? "others" : "the same");
        }
        CHECK(ran == steps[i].runs && others == steps[i].others);
        stopped_at(&d, now, steps[i].told, steps[i].standing);
        stopped_at(&d, cold, steps[i].told, steps[i].standing);
        CHECK(litryn_document_semantics_equal(now, cold));
        litryn_document_semantics_release(held);
        litryn_document_semantics_release(cold);
        held = now;
    }

    /* No allocation failing leaves part of a collection, or changes the last. */
    static const edit ends = {"the last call ends", "(n: 40)", 5, 1, ""};
    litryn_content_splice splice;
    size_t root_child = 0;
    CHECK(document_edit(&d, &ends, &splice, &root_child) == 1);
    graph_built(&d, &request);
    test_allocator_state memory = {0};
    litryn_document_semantics *again = NULL;
    CHECK(litryn_document_semantics_collect(test_allocator_make(&memory), &request, held, &again) ==
              LITRYN_OK &&
          again);
    const size_t attempts = memory.attempts;
    litryn_document_semantics_release(again);
    CHECK(!memory.live_count && !memory.metadata_error);
    for (size_t fail = 1; fail <= attempts; fail += 1 + attempts / 300)
    {
        memory = (test_allocator_state){.fail_on_attempt = fail};
        again = NULL;
        CHECK(litryn_document_semantics_collect(test_allocator_make(&memory), &request, held,
                                                &again) == LITRYN_ERROR_OUT_OF_MEMORY &&
              !again && !memory.live_count && !memory.metadata_error);
    }
    litryn_document_semantics_release(held);
    document_close(&d);
    puts("PASS a command's limit is met once and told once, whatever is edited");
}

/* A total of a document's calls is over every one of them, once: one an edit writes, also where the
 * note it makes ends the walk that met it, and one the edit leaves as it was. So a text that shows
 * calls is evaluated whole where they have a total between them. */
static void a_total_counts_every_call_once(const char *text, const edit *put)
{
    const litryn_allocator a = litryn_allocator_system();
    document d;
    document_open(&d, text);
    litryn_document_request request;
    graph_built(&d, &request);
    request.text =
        (litryn_text_reuse){.locate = locate_text, .locate_user = d.authored, .chunks = a};
    pass last;
    CHECK(pass_make(a, request, NULL, &last) == LITRYN_OK && last.preview.view);

    litryn_authored_result *before = NULL;
    CHECK(litryn_authored_reuse_share(d.authored, &before) == LITRYN_OK);
    litryn_content_splice splice;
    size_t root_child = 0;
    CHECK(document_edit(&d, put, &splice, &root_child) == 1);
    litryn_document_semantics *held = evaluated(&d, &request);
    request.document.semantics = litryn_document_semantics_index(held);
    request.text =
        (litryn_text_reuse){.locate = locate_text, .locate_user = d.authored, .chunks = a};
    litryn_document_report whole;
    CHECK(litryn_document_evaluate(a, &request, &whole) == LITRYN_OK && whole.result &&
          whole.work.replays == 1 && whole.work.table_entries);
    const litryn_edit_range touched = {splice.start, splice.end, splice.length};
    request.last = last.preview.view;
    request.change = (litryn_story_change){.stated = true, .touched = &touched, .touched_count = 1};
    for (size_t less = 0; less < 2; ++less)
    {
        request.limits.table_entries = whole.work.table_entries - less;
        litryn_document_report now;
        CHECK(litryn_document_evaluate(a, &request, &now) == LITRYN_OK);
        CHECK(now.outcome == (less ? LITRYN_DOCUMENT_LIMIT : LITRYN_DOCUMENT_EVALUATED) &&
              now.limit == (less ? LITRYN_DOCUMENT_LIMIT_TABLE : LITRYN_DOCUMENT_LIMIT_NONE) &&
              now.work.replays == 1);
        litryn_document_destroy(now.result);
        litryn_document_report_release(&now);
    }
    litryn_document_destroy(whole.result);
    litryn_document_report_release(&whole);
    litryn_document_semantics_release(held);
    pass_drop(&last);
    litryn_authored_result_destroy(before);
    document_close(&d);
    printf("PASS every call counts once against a total beside %s\n", put->name);
}

static void totals_count_every_call_once(void)
{
    static const edit written = {"a written call that makes a note", "First words", 11, 0,
                                 " \\noted{it}"};
    static const edit letter = {"a letter elsewhere in its text", "Last", 4, 0, "s"};
    a_total_counts_every_call_once(COMMANDS "\\paginate(s){First words.\n\nLast words.}\n",
                                   &written);
    a_total_counts_every_call_once(
        "\\command(loud, takes: inline){return doc.content{doc.forward(body), '!'}}\n"
        "\\paginate(s){First \\loud{words}.\n\nLast words.}\n",
        &letter);
}

/* A call's footnote stands in no other, written or a call's, and a written one in no call's: it
 * stands as its bytes there, one problem at it, and every other note of the text is set. One in an
 * endnote is a footnote. */
static void a_footnote_in_a_footnote_stands_alone(void)
{
    static const struct
    {
        const char *text, *at; /* None: it is set. */
    } cases[] = {
        {"Two\\footnote{Three \\x{four}.} here.", "\\x{four}"},
        {"Two\\x{Three \\x{four}.} here.", "\\x{four}"},
        {"Two\\x{Three \\footnote{four}.} here.", "\\footnote{four}"},
        {"Two\\footnote{Three \\strong{and \\x{four}}.\n\nFive.} here.", "\\x{four}"},
        {"Two\\endnote{Three \\x{four}.} here.\n\n\\endnotes", NULL},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        char source[1024];
        const int length =
            snprintf(source, sizeof(source),
                     "\\command(x, takes: inline){return doc.footnote{body = doc.forward(body)}}\n"
                     "\\paginate(s){One\\footnote{Its own.}.\n\n%s\n}\n",
                     cases[i].text);
        CHECK(length > 0 && (size_t)length < sizeof(source));
        document d;
        document_open(&d, source);
        litryn_document_request request;
        litryn_document_semantics *held = evaluated(&d, &request);
        request.document.semantics = litryn_document_semantics_index(held);
        litryn_document_report report;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK &&
              report.outcome == LITRYN_DOCUMENT_EVALUATED && report.result);
        const litryn_content_realization *r = litryn_document_realization(report.result);
        litryn_text_itemization_view items;
        CHECK(litryn_text_itemization_get(litryn_content_realization_items(r), &items) ==
              LITRYN_OK);
        const litryn_text_notes *const notes = litryn_text_sequence_notes(items.chunks);
        CHECK(litryn_text_notes_paired(notes) && litryn_text_notes_count(notes) == 2);
        CHECK(litryn_document_problem_count(report.result) == (cases[i].at != NULL));
        if (cases[i].at)
        {
            char shown[512];
            const litryn_semantic_issue told = litryn_document_unknown(report.result, 0);
            CHECK(litryn_semantic_issue_code(&told) == 3301 &&
                  told.origin.start == (size_t)(strstr(source, cases[i].at) - source));
            CHECK(strstr(text_copy(&items, shown, sizeof(shown)), cases[i].at));
        }
        litryn_document_destroy(report.result);
        litryn_document_report_release(&report);
        litryn_document_semantics_release(held);
        document_close(&d);
    }
    puts("PASS a footnote in a footnote, where a call makes one of the two, stands as its bytes "
         "with one problem, and is set in an endnote");
}

int main(void)
{
    names_hold();
    collected_notes_name_nothing_else();
    a_forwarded_body_lists_as_written(FORWARDED);
    char listed[8192];
    forwarded_lists(listed, sizeof(listed));
    a_forwarded_body_lists_as_written(listed);
    an_index_lists_what_shows();
    pictures_stand_at_their_calls();
    a_reference_shows_the_title();
    pages_are_set_as_read();
    an_edit_runs_its_own_calls();
    calls_in_long_lists();
    a_limit_is_met_once();
    totals_count_every_call_once();
    a_footnote_in_a_footnote_stands_alone();
    return EXIT_SUCCESS;
}
