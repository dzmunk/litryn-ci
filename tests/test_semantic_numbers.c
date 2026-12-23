/* The numbered semantic index made from the last one (PUBLISHING "The semantic index by chunk"):
 * after each edit it is the index a build from nothing gives, it states every entry the edit
 * changed and no other, a failed build leaves nothing behind, and what it makes does not grow with
 * the text. */
#include "authored_update.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "publishing.h"
#include "syntax_evidence.h"
#include "test.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const litryn_source_id ID = {817};

typedef struct document
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_authored_sidecar *sidecar;
    litryn_publishing_report graph;
} document;

static void document_open(document *d, const char *text)
{
    const litryn_allocator a = litryn_allocator_system();
    *d = (document){0};
    CHECK(litryn_source_create(a, text, strlen(text), &d->source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &d->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &d->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(d->tokens, d->source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(d->syntax, d->source, d->tokens, 1) == LITRYN_OK);
    CHECK(litryn_authored_update_initialize(a, d->source, d->syntax, ID, &d->authored, &d->sidecar,
                                            NULL) == LITRYN_OK);
    CHECK(litryn_publishing_build_values(a, d->source, ID, d->authored, NULL, NULL, NULL, NULL,
                                         NULL, &d->graph) == LITRYN_OK &&
          d->graph.result);
}

static void document_close(document *d)
{
    litryn_publishing_report_destroy(&d->graph);
    litryn_authored_sidecar_destroy(d->sidecar);
    litryn_authored_result_destroy(d->authored);
    litryn_syntax_tree_destroy(d->syntax);
    litryn_token_stream_destroy(d->tokens);
    litryn_source_destroy(d->source);
    *d = (document){0};
}

/* An edit: `removed` bytes `skip` past where `find` is found, or with WHOLE all it finds,
 * replaced. */
#define WHOLE SIZE_MAX

typedef struct edit
{
    const char *name, *find;
    size_t skip, removed;
    const char *text;
} edit;

static size_t place_of(const document *d, const char *find)
{
    const size_t length = litryn_source_length(d->source), n = strlen(find);
    char *all = malloc(length + 1);
    CHECK(all && litryn_source_copy(d->source, litryn_source_revision(d->source), 0, length, all) ==
                     LITRYN_OK);
    all[length] = 0;
    const char *at = strstr(all, find);
    CHECK(at && n);
    const size_t place = (size_t)(at - all);
    free(all);
    return place;
}

/* Applies the edit to the source and the authored result, and states it as one splice. */
static litryn_content_splice document_edit(document *d, const edit *e, size_t *root_child)
{
    const litryn_u64 revision = litryn_source_revision(d->source);
    const size_t start = place_of(d, e->find) + e->skip;
    const size_t made = strlen(e->text), length = litryn_source_length(d->source);
    const size_t removed = e->removed == WHOLE ? strlen(e->find) : e->removed;
    const litryn_source_edit write = {start, removed, e->text, made};
    const litryn_text_change change = {start, removed, made};
    const litryn_text_transition transition = {
        revision, revision + 1, length, length - removed + made, &change, 1};
    litryn_syntax_evidence *evidence = NULL;
    litryn_authored_result *next = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    litryn_authored_update_measurement m;
    CHECK(litryn_source_apply(d->source, revision, &write, 1) == LITRYN_OK);
    CHECK(litryn_token_stream_update(d->tokens, d->source, &transition) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update_evidenced(d->syntax, d->source, d->tokens, &transition,
                                              &evidence) == LITRYN_OK);
    CHECK(litryn_authored_update(d->authored, d->sidecar, d->source, d->syntax, ID, &transition,
                                 evidence, &next, &sidecar, &m) == LITRYN_OK);
    CHECK(m.body_spliced && !m.full_lower_calls && m.body_span_count == 1);
    const litryn_content_splice splice = {.first = m.body_spans[0].first,
                                          .was = m.body_spans[0].count,
                                          .made = m.body_spans[0].made,
                                          .start = start,
                                          .end = start + removed,
                                          .length = made,
                                          .paired = m.body_paired};
    *root_child = m.body_story;
    litryn_syntax_evidence_destroy(evidence);
    litryn_authored_sidecar_destroy(d->sidecar);
    litryn_authored_result_destroy(d->authored);
    d->authored = next;
    d->sidecar = sidecar;
    return splice;
}

static bool same_text(const char *a, const char *b)
{
    return !strcmp(a ? a : "", b ? b : "");
}

/* What a reader reads of an entry, but where it is written. */
static bool same_entry(const litryn_semantic_entry *a, const litryn_semantic_entry *b)
{
    return a->kind == b->kind && a->level == b->level && a->numbered == b->numbered &&
           a->listed == b->listed && a->reading == b->reading && same_text(a->number, b->number) &&
           same_text(a->label, b->label) && same_text(a->title, b->title);
}

static bool same_origin(litryn_authored_origin a, litryn_authored_origin b)
{
    return a.start == b.start && a.length == b.length;
}

/* `x` is `cold`, the index of the same authored result made from nothing. */
static void index_equal(const litryn_semantic_index *x, const litryn_semantic_index *cold)
{
    const size_t count = litryn_semantic_count(cold);
    CHECK(litryn_semantic_count(x) == count && !litryn_semantic_at(x, count));
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_semantic_entry *a = litryn_semantic_at(x, i);
        const litryn_semantic_entry *b = litryn_semantic_at(cold, i);
        CHECK(same_entry(a, b) && a->node.index == b->node.index &&
              litryn_semantic_place(x, a) == i && litryn_semantic_find_node(x, a->node) == a);
        CHECK(same_origin(litryn_semantic_origin(x, a), litryn_semantic_origin(cold, b)));
    }
    litryn_semantic_records_cursor p = {0}, q = {0};
    for (const litryn_semantic_reference *a, *b;;)
    {
        a = litryn_semantic_next_reference(x, &p);
        b = litryn_semantic_next_reference(cold, &q);
        CHECK(!a == !b);
        if (!a)
        {
            break;
        }
        CHECK(same_text(a->label, b->label) && a->story == b->story);
    }
    CHECK(litryn_semantic_issue_count(x) == litryn_semantic_issue_count(cold));
    for (size_t i = 0; i < litryn_semantic_issue_count(x); ++i)
    {
        const litryn_semantic_issue a = litryn_semantic_issue_at(x, i);
        const litryn_semantic_issue b = litryn_semantic_issue_at(cold, i);
        CHECK(a.kind == b.kind && same_origin(a.origin, b.origin));
    }
}

typedef struct listed
{
    size_t place;
    litryn_semantic_entry entry;
    char *number, *label, *title;
} listed;

/* An index's entries kept apart from it, by node. */
typedef struct entries
{
    listed *of;
    size_t count;
} entries;

static char *kept_text(const char *text)
{
    const size_t n = strlen(text ? text : "") + 1;
    char *copy = malloc(n);
    CHECK(copy);
    memcpy(copy, text ? text : "", n);
    return copy;
}

static entries entries_keep(const litryn_semantic_index *x)
{
    entries e = {.count = litryn_semantic_count(x)};
    e.of = calloc(e.count + 1, sizeof(*e.of));
    CHECK(e.of);
    for (size_t i = 0; i < e.count; ++i)
    {
        listed *l = &e.of[i];
        *l = (listed){.place = i, .entry = *litryn_semantic_at(x, i)};
        l->entry.number = l->number = kept_text(l->entry.number);
        l->entry.label = l->label = kept_text(l->entry.label);
        l->entry.title = l->title = kept_text(l->entry.title);
    }
    return e;
}

static void entries_drop(entries *e)
{
    for (size_t i = 0; i < e->count; ++i)
    {
        free(e->of[i].number);
        free(e->of[i].label);
        free(e->of[i].title);
    }
    free(e->of);
    *e = (entries){0};
}

static const listed *entry_of(const entries *e, litryn_u32 node)
{
    for (size_t i = 0; i < e->count; ++i)
    {
        if (e->of[i].entry.node.index == node)
        {
            return &e->of[i];
        }
    }
    return NULL;
}

static bool names(const litryn_vector *changed, litryn_u32 node)
{
    const litryn_u32 *nodes = changed->data;
    for (size_t i = 0; i < changed->length; ++i)
    {
        if (nodes[i] == node)
        {
            return true;
        }
    }
    return false;
}

/* The statement names every entry that differs, and none that neither differs nor moved. */
static void changes_exact(const litryn_semantic_changes *c, const entries *was, const entries *now)
{
    CHECK(c->stated);
    for (size_t i = 0; i < now->count; ++i)
    {
        const litryn_u32 node = now->of[i].entry.node.index;
        const listed *old = entry_of(was, node);
        CHECK((old && same_entry(&old->entry, &now->of[i].entry)) || names(&c->changed, node));
    }
    for (size_t i = 0; i < was->count; ++i)
    {
        const litryn_u32 node = was->of[i].entry.node.index;
        CHECK(entry_of(now, node) || names(&c->changed, node));
    }
    const litryn_u32 *nodes = c->changed.data;
    for (size_t i = 0; i < c->changed.length; ++i)
    {
        const listed *old = entry_of(was, nodes[i]), *new = entry_of(now, nodes[i]);
        CHECK(!i || nodes[i - 1] < nodes[i]);
        CHECK(old || new);
        CHECK(!old || !new || !same_entry(&old->entry, &new->entry) || old->place != new->place);
    }
}

/* Takes one edit: the graph derived from the last, and with `sweep` every allocation of that build
 * failing in turn. Returns the pieces the index made. */
static size_t take(document *d, const edit *e, bool sweep, size_t *failures)
{
    const litryn_allocator a = litryn_allocator_system();
    size_t root_child = 0, chunks = 0;
    const litryn_content_splice splice = document_edit(d, e, &root_child);
    const litryn_semantic_index *before = litryn_publishing_semantics(d->graph.result);
    entries was = entries_keep(before);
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
    index_equal(x, litryn_publishing_semantics(cold.result));
    litryn_publishing_report_destroy(&cold);
    entries is = entries_keep(x);
    litryn_semantic_changes changes;
    CHECK(litryn_semantic_changes_init(&changes, a) == LITRYN_OK);
    CHECK(litryn_semantic_changes_state(&changes, x, last, 1) == LITRYN_OK);
    changes_exact(&changes, &was, &is);
    litryn_semantic_changes_destroy(&changes);
    litryn_semantic_numbers_drop(last);
    entries_drop(&was);
    entries_drop(&is);
    return x->made;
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
    {"a letter in a footnote's body", "Its body", 3, 0, "x"},
    {"a footnote added before the others", "Plainx", 6, 0, "\\footnote{New.}"},
    {"a footnote taken away", "\\footnote{New.}", 0, WHOLE, ""},
    {"an endnote after its collector", "The end", 7, 0, "\\endnote{Lost.}"},
    {"a collector after it", "\\endnote{Lost.}.", 16, 0, "\n\n\\endnotes"},
    {"the first collector taken away", "\\endnotes\n\n\\heading", 0, 11, ""},
    {"an item added first", "\\item{alpha}", 0, 0, "\\item{new}"},
    {"the list made bulleted", "kind: numbered", 6, 8, "bulleted"},
    {"a figure without its label", "\\figure(pic)", 7, 5, ""},
    {"a figure's caption", "{A picture}", 1, 1, "The"},
    {"the first figure taken away", "\\figure{" PICTURE "\\caption{The picture}}\n\n", 0, WHOLE,
     ""},
    {"a heading taken away", "\\heading(zero){None}\n\n", 0, WHOLE, ""},
};

/* `sections` like sections, edited near the start. */
static void work_is_flat(void)
{
    static const edit edits[] = {
        {"a letter in prose", "Text 3", 4, 0, "x"},
        {"a letter in a heading", "{Section 3}", 8, 0, "x"},
        {"a letter in a note", "Note 3", 4, 0, "x"},
        {"a paragraph split", "Textx 3", 5, 1, "\n\n"},
        {"a paragraph joined", "Textx\n\n3", 5, 2, " "},
    };
    size_t made[2][sizeof(edits) / sizeof(*edits)];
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
            made[k][i] = take(&d, &edits[i], false, NULL);
        }
        document_close(&d);
    }
    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        if (made[0][i] != made[1][i] || made[1][i] > 8)
        {
            fprintf(stderr, "%s: %zu pieces made of 40 sections, %zu of 400\n", edits[i].name,
                    made[0][i], made[1][i]);
        }
        CHECK(made[0][i] == made[1][i] && made[1][i] <= 8);
    }
    puts("PASS an edit makes as many pieces in 400 sections as in 40");
}

int main(void)
{
    document d;
    size_t failures = 0;
    document_open(&d, TEXT);
    for (size_t i = 0; i < sizeof(EDITS) / sizeof(*EDITS); ++i)
    {
        if (getenv("LITRYN_TEST_TRACE"))
        {
            fprintf(stderr, "%s\n", EDITS[i].name);
        }
        (void)take(&d, &EDITS[i], !test_size_reduced() || i % 4 == 0, &failures);
    }
    document_close(&d);
    printf("PASS %zu edits each give the index a build from nothing gives and state what they "
           "changed; %zu allocation failures leave nothing\n",
           sizeof(EDITS) / sizeof(*EDITS), failures);
    work_is_flat();
    return 0;
}
