/* The numbered semantic index made from the last one (PUBLISHING "The semantic index by chunk"):
 * after each edit it is the index a build from nothing gives, it states every entry the edit
 * changed and no other, a failed build leaves nothing behind, and what it makes does not grow with
 * the text. */
#include "authored_update.h"
#include "library.h"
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

/* Applies the edit to the source and the authored result, and states it as one splice of the text,
 * or, outside the text, as none: how many. */
static size_t document_edit(document *d, const edit *e, litryn_content_splice *splice,
                            size_t *root_child)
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
    CHECK(!m.full_lower_calls && m.body_span_count == (size_t)m.body_spliced);
    const litryn_authored_body_span outside = {0};
    const litryn_authored_body_span *span = m.body_spliced ? m.body_spans : &outside;
    const size_t spans = m.body_span_count;
    *splice = (litryn_content_splice){.first = span->first,
                                      .was = span->count,
                                      .made = span->made,
                                      .start = start,
                                      .end = start + removed,
                                      .length = made};
    *root_child = m.body_story;
    litryn_syntax_evidence_destroy(evidence);
    litryn_authored_sidecar_destroy(d->sidecar);
    litryn_authored_result_destroy(d->authored);
    d->authored = next;
    d->sidecar = sidecar;
    return spans;
}

static bool same_text(const char *a, const char *b)
{
    return !strcmp(a ? a : "", b ? b : "");
}

/* What a reader reads of an entry, but where it is written: an item's value where its list is
 * numbered or gives a numbering, and not where it shows a bullet. */
static bool same_entry(const litryn_semantic_entry *a, const litryn_semantic_entry *b)
{
    const bool valued = a->numbered || a->numbering.style || a->numbering.length;
    return a->kind == b->kind && a->level == b->level && a->numbered == b->numbered &&
           a->listed == b->listed && a->reading == b->reading && same_text(a->number, b->number) &&
           same_text(a->label, b->label) && same_text(a->title, b->title) &&
           a->numbering.style == b->numbering.style && a->numbering.length == b->numbering.length &&
           (a->value == b->value || !valued);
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
    const litryn_semantic_story *a = x->stories.data;
    const litryn_semantic_story *b = cold->stories.data;
    CHECK(x->calls == cold->calls && x->stories.length == cold->stories.length);
    for (size_t i = 0; i < x->stories.length; ++i)
    {
        CHECK(a[i].story == b[i].story && a[i].calls == b[i].calls && a[i].names == b[i].names);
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

/* The first entry with the id `label`, which it names. */
static const listed *first_named(const entries *e, const char *label)
{
    for (size_t i = 0; i < e->count; ++i)
    {
        if (*label && !strcmp(e->of[i].label, label))
        {
            return &e->of[i];
        }
    }
    return NULL;
}

/* Every id of `of` that names an entry in one of the two alone, or another, is stated by its key.
 */
static void ids_stated(const litryn_vector *ids, const entries *of, const entries *was,
                       const entries *now)
{
    const litryn_u64 *keys = ids->data;
    for (size_t i = 0; i < of->count; ++i)
    {
        const listed *a = first_named(was, of->of[i].label);
        const listed *b = first_named(now, of->of[i].label);
        if ((!a && !b) || (a && b && a->entry.node.index == b->entry.node.index))
        {
            continue;
        }
        const litryn_u64 key = litryn_semantic_id_key(of->of[i].label);
        size_t at = 0;
        while (at < ids->length && keys[at] != key)
        {
            ++at;
        }
        CHECK(at < ids->length);
    }
}

/* Whether an entry of `e` has an id of this key. */
static bool keyed(const entries *e, litryn_u64 key)
{
    for (size_t i = 0; i < e->count; ++i)
    {
        if (*e->of[i].label && litryn_semantic_id_key(e->of[i].label) == key)
        {
            return true;
        }
    }
    return false;
}

/* An id's key gives what the id names, and nothing else here: no two ids of the text share one. */
static void ids_found(const litryn_semantic_index *x, const entries *now)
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

/* The statement names every entry that differs, and none that neither differs nor is a heading, a
 * figure or a table that moved, whose page is told by its place; and every id that names another
 * entry than it did, and none that no entry has or had. */
static void changes_exact(const litryn_semantic_changes *c, const entries *was, const entries *now)
{
    CHECK(c->stated && !c->elements);
    ids_stated(&c->ids, was, was, now);
    ids_stated(&c->ids, now, was, now);
    const litryn_u64 *keys = c->ids.data;
    for (size_t i = 0; i < c->ids.length; ++i)
    {
        CHECK(!i || keys[i - 1] < keys[i]);
        CHECK(keyed(was, keys[i]) || keyed(now, keys[i]));
    }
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
        const bool paged = new && (new->entry.kind == LITRYN_SEMANTIC_HEADING ||
                                   new->entry.kind == LITRYN_SEMANTIC_FIGURE ||
                                   new->entry.kind == LITRYN_SEMANTIC_TABLE);
        CHECK(!old || !new || !same_entry(&old->entry, &new->entry) ||
              (paged && old->place != new->place));
    }
}

/* Takes one edit: the graph derived from the last, and with `sweep` every allocation of that build
 * failing in turn. Returns the pieces the index made. */
static size_t take(document *d, const edit *e, bool sweep, size_t *failures)
{
    const litryn_allocator a = litryn_allocator_system();
    size_t root_child = 0, chunks = 0;
    litryn_content_splice splice;
    CHECK(document_edit(d, e, &splice, &root_child) == 1);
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
    ids_found(x, &is);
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
        index_equal(x, whole);
        litryn_publishing_report_destroy(&cold);
        litryn_publishing_report_destroy(&d.graph);
        d.graph = now;
    }
    document_close(&d);
    puts("PASS what a call is written with is read where its name is a command's that makes text");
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
    calls_are_read_by_the_commands();
    work_is_flat();
    return 0;
}
