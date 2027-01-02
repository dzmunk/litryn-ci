/* A graph's declarations taken from the graph before it: after every edit the graph is the one a
 * full reading gives, and just the declarations that the edit, or what they asked for by name,
 * touches are read again. */
#include "authored_update.h"
#include "litryn/allocator.h"
#include "litryn/change.h"
#include "litryn/lexer.h"
#include "litryn/source.h"
#include "litryn/syntax.h"
#include "publishing_rows.h"
#include "syntax_internal.h"
#include "test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
    SOURCE_ID = 91,
    LONGEST = 16384
};

typedef struct fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_authored_sidecar *sidecar;
} fixture;

static bool fixture_init(fixture *f, const char *text)
{
    const litryn_allocator a = litryn_allocator_system();
    *f = (fixture){0};
    CHECK(litryn_source_create(a, text, strlen(text), &f->source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &f->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &f->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f->tokens, f->source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f->syntax, f->source, f->tokens, 1) == LITRYN_OK);
    CHECK(litryn_authored_update_initialize(a, f->source, f->syntax, (litryn_source_id){SOURCE_ID},
                                            &f->authored, &f->sidecar, NULL) == LITRYN_OK);
    return true;
}

static void fixture_destroy(fixture *f)
{
    litryn_authored_sidecar_destroy(f->sidecar);
    litryn_authored_result_destroy(f->authored);
    litryn_syntax_tree_destroy(f->syntax);
    litryn_token_stream_destroy(f->tokens);
    litryn_source_destroy(f->source);
}

/* The first `was` from the first `after` on becomes `now`. */
static bool replace(fixture *f, const char *after, const char *was, const char *now)
{
    static char text[LONGEST];
    const size_t length = litryn_source_length(f->source);
    const litryn_u64 revision = litryn_source_revision(f->source);
    CHECK(length < sizeof(text) &&
          litryn_source_copy(f->source, revision, 0, length, text) == LITRYN_OK);
    text[length] = '\0';
    const char *from = strstr(text, after);
    CHECK(from);
    const char *at = strstr(from, was);
    CHECK(at);
    const size_t start = (size_t)(at - text);
    const litryn_source_edit edit = {start, strlen(was), now, strlen(now)};
    const litryn_text_change change = {start, strlen(was), strlen(now)};
    const litryn_text_transition transition = {
        revision, revision + 1, length, length - strlen(was) + strlen(now), &change, 1};
    litryn_syntax_evidence *evidence = NULL;
    litryn_authored_result *result = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    CHECK(litryn_source_apply(f->source, revision, &edit, 1) == LITRYN_OK);
    CHECK(litryn_token_stream_update(f->tokens, f->source, &transition) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update_evidenced(f->syntax, f->source, f->tokens, &transition,
                                              &evidence) == LITRYN_OK);
    CHECK(litryn_authored_update(f->authored, f->sidecar, f->source, f->syntax,
                                 (litryn_source_id){SOURCE_ID}, &transition, evidence, &result,
                                 &sidecar, NULL) == LITRYN_OK);
    litryn_syntax_evidence_destroy(evidence);
    litryn_authored_sidecar_destroy(f->sidecar);
    litryn_authored_result_destroy(f->authored);
    f->authored = result;
    f->sidecar = sidecar;
    return true;
}

/* How many of `now`'s declarations are read: those whose rows `last` does not hold. */
static bool declarations_read(const litryn_publishing *last, const litryn_publishing *now,
                              size_t *out)
{
    CHECK(now->rows && now->rows->chunks);
    const size_t count = litryn_driver_sequence_count(now->rows->chunks);
    const size_t had = last && last->rows ? litryn_driver_sequence_count(last->rows->chunks) : 0;
    *out = 0;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_driver_chunk chunk;
        CHECK(litryn_driver_sequence_chunk(now->rows->chunks, i, &chunk) == LITRYN_OK);
        bool taken = false;
        for (size_t k = 0; chunk.record && !taken && k < had; ++k)
        {
            litryn_driver_chunk other;
            CHECK(litryn_driver_sequence_chunk(last->rows->chunks, k, &other) == LITRYN_OK);
            taken = other.record == chunk.record;
        }
        if (!taken && getenv("LITRYN_DECLARATIONS"))
        {
            fprintf(stderr, " %zu", i);
        }
        *out += !taken;
    }
    return true;
}

/* Every kind of declaration; seven of them, and the eighth's place is in the steps. */
static const char document[] =
    "\\let(gap: 0.25in)\n"
    "\\let(wide: gap * 4)\n"
    "\\let(unused: 1in)\n"
    "\\let(tint: (r: 128, g: 0, b: 0))\n"
    "\\style(base, font-size: 11pt)\n"
    "\\style(box, fill: (r: 230, g: 230, b: 255))\n"
    "\\document(style: base)\n"
    "\n"
    "\\artwork(mark){\\rectangle(x: 0in, y: 0in, width: 1in, height: 0.5in, fill: tint)}\n"
    "\n"
    "\\page(first, width: 6in, height: 8in){\n"
    "  \\frame(one, x: gap, y: 0.5in, width: 3in, height: 2in, style: box){One.}\n"
    "  \\frame(x: 0.5in, y: 4in, width: 3in, height: 1in){Unnamed.}\n"
    "}\n"
    "\n"
    "\\story(told, through: [left, right]){\n"
    "Told here.\n"
    "}\n"
    "\n"
    "\\page(second, width: 6in, height: 8in){\n"
    "  \\frame(left, x: 0.5in, y: 0.5in, width: wide, height: 2in)\n"
    "  \\frame(right, x: 3in, y: 0.5in, width: 2in, height: 2in)\n"
    "  \\group(pair, x: 0.5in, y: 4in){\n"
    "    \\rectangle(x: 0in, y: 0in, width: 1in, height: 1in, fill: tint, stroke: black)\n"
    "    \\ellipse(x: 1.5in, y: 0in, width: 1in, height: 1in)\n"
    "  }\n"
    "}\n"
    "\n"
    "\\paginate(text, width: 6in, height: 8in){\n"
    "Before.\n"
    "\n"
    "\\page(between){\\rectangle(x: 1in, y: 1in, width: 1in, height: 1in)}\n"
    "\n"
    "After.\n"
    "}\n"
    "\n"
    "\\spread{\n"
    "  \\page(even, width: 6in, height: 8in){}\n"
    "  \\page(odd, width: 6in, height: 8in){\\frame(x: 1in, y: 1in, width: 2in, height: "
    "1in){Odd.}}\n"
    "  \\ellipse(x: 5in, y: 1in, width: 2in, height: 2in)\n"
    "}\n"
    "\n"
    "\\page(last, width: 6in, height: 8in){\n"
    "  \\frame(x: 0.5in, y: 0.5in, width: 3in, height: 1in){Last.}\n"
    "}\n";

enum
{
    DECLARATIONS = 7
};

typedef struct step
{
    const char *what;
    const char *after, *was, *now;
    size_t read; /* How many declarations are read. */
} step;

/* One that the edit meets at an end is read too, and one made anew with the one before it. A frame
 * without a name is numbered by those before it, and a value by its row, where another is asked
 * for: those after a new one are then read. */
static const step steps[] = {
    {"a word of a frame's text", "Unnamed", "Unnamed", "Without a name", 1},
    {"where a frame stands", "frame(one", "0.5in", "0.75in", 1},
    {"a number one page asks for", "let(gap", "0.25in", "0.3in", 2},
    {"one nothing asks for", "let(unused", "1in", "2in", 0},
    {"a colour an artwork and a page ask for", "let(tint", "128", "64", 2},
    {"a style objects read", "style(box", "230", "200", DECLARATIONS - 1},
    {"an empty line between declarations", "\n\\story(told", "", "\n", 1},
    {"a comment before all", "\\let(gap", "\\let(gap", "-- One.\n\\let(gap", 1},
    {"a page more", "\\story(told", "\\story(told",
     "\\page(more, width: 6in, height: 8in){\\frame(x: gap, y: 1in, width: 1in, height: 1in)"
     "{More.}}\n\\story(told",
     DECLARATIONS},
    {"its frame named", "page(more", "frame(x", "frame(extra, x", DECLARATIONS - 1},
    {"that page again away", "\\page(more",
     "\\page(more, width: 6in, height: 8in){\\frame(extra, x: gap, y: 1in, width: 1in, height: "
     "1in){More.}}\n",
     "", 1},
    {"the document's paper", "document(style: base", "base", "base, width: 7in", DECLARATIONS},
    {"a value more", "\\let(unused", "\\let(unused", "\\let(added: 3in)\n\\let(unused", 3},
    {"and asked for", "page(last", "0.5in", "added / 6", 1},
    {"an inserted page's shape", "page(between", "1in", "2in", 1},
    {"a page of a spread", "page(odd", "1in", "1.5in", 1},
    {"a story's route", "through: [left, right]", "left, right", "right, left", 1},
    {"bytes at the end of the last page", "page(last", "}\n}\n",
     "}\n  \\ellipse(x: 1in, y: 2in, width: 1in, height: 1in)}\n", 2},
    {"the last of them away", "page(last", "height: 1in)}\n", "height: 1in)\n}\n", 2},
    {"a frame without its style", "frame(one", ", style: box", "", 1},
    {"pages with sides, and layers", "document(style: base", "width: 7in",
     "width: 7in, binding: left, margin: (inside: 1.25in, outside: 0.5in, top: 0.5in, bottom: "
     "0.5in), layers: [below, above], default-layer: below",
     DECLARATIONS},
    {"boxes that come with the side", "page(first", "{\n",
     "{\n  \\rectangle(area: margins, stroke: black)\n  \\frame(aside, area: margins){Aside.}\n",
     1},
    {"and on the page's other side", "page(second", "{\n",
     "{\n  \\rectangle(area: margins, stroke: black)\n  \\frame(beside, area: margins){Aside.}\n",
     1},
    {"an artwork on every page", "paginate(text", "text", "text, decorations: [mark]", 2},
    {"a layer of it", "artwork(mark", "fill: tint", "fill: tint, layer: above", 1},
    {"a word where all that stands", "Without a name", "Without a name", "Unnamed", 1},
};

/* Each step alone, one after another: the oracle reads every graph whole too, and every
 * declaration that was taken. */
static bool steps_follow(void)
{
    fixture f;
    CHECK(fixture_init(&f, document));
    litryn_publishing_report last = {0};
    size_t wrong = 0;
    for (size_t i = 0; i <= sizeof(steps) / sizeof(*steps); ++i)
    {
        const step *s = i ? steps + i - 1 : NULL;
        CHECK(!s || replace(&f, s->after, s->was, s->now));
        const litryn_publishing_derivation from = {.last = last.result, .verify = true};
        litryn_publishing_report now = {0};
        const litryn_result r = litryn_publishing_build_values(
            litryn_allocator_system(), f.source, (litryn_source_id){SOURCE_ID}, f.authored, NULL,
            NULL, NULL, NULL, NULL, &from, &now);
        size_t read = 0;
        const litryn_vector *problems = now.result ? &now.result->problems : NULL;
        if (r != LITRYN_OK || !problems || problems->length)
        {
            const litryn_publishing_problem *p =
                problems && problems->length ? problems->data : NULL;
            fprintf(stderr, "%s: result %d outcome %d hint %d at byte %zu\n",
                    s ? s->what : "the document", (int)r, (int)now.outcome, p ? (int)p->hint : 0,
                    p ? p->origin.start : 0);
        }
        CHECK(r == LITRYN_OK && problems && !problems->length);
        CHECK(declarations_read(last.result, now.result, &read));
        if (getenv("LITRYN_DECLARATIONS"))
        {
            fprintf(stderr, ": read for %s\n", s ? s->what : "the document");
        }
        if (s && read != s->read)
        {
            fprintf(stderr, "%s: %zu declarations read, not %zu\n", s->what, read, s->read);
            ++wrong;
        }
        litryn_publishing_report_destroy(&last);
        last = now;
    }
    litryn_publishing_report_destroy(&last);
    fixture_destroy(&f);
    CHECK(!wrong);
    puts("PASS a graph's declarations: read again where the edit or what they ask for says so");
    return true;
}

/* Every allocation of a graph that takes declarations may fail: it says so, and the graph before
 * it stands, from which the next one is made whole. */
static bool failures_keep_the_last(void)
{
    const step *s = steps + 1;
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    fixture f;
    CHECK(fixture_init(&f, document));
    litryn_publishing_report last = {0};
    const litryn_publishing_derivation none = {0};
    CHECK(litryn_publishing_build_values(a, f.source, (litryn_source_id){SOURCE_ID}, f.authored,
                                         NULL, NULL, NULL, NULL, NULL, &none, &last) == LITRYN_OK &&
          last.result);
    CHECK(replace(&f, s->after, s->was, s->now));
    const litryn_publishing_derivation from = {.last = last.result};
    const size_t held = state.live_count;
    size_t failed = 0;
    for (size_t k = 1;; ++k)
    {
        state.fail_on_attempt = state.attempts + k;
        litryn_publishing_report now = {0};
        const litryn_result r =
            litryn_publishing_build_values(a, f.source, (litryn_source_id){SOURCE_ID}, f.authored,
                                           NULL, NULL, NULL, NULL, NULL, &from, &now);
        size_t read = 0;
        const bool made = r == LITRYN_OK;
        CHECK(made ? now.result && declarations_read(last.result, now.result, &read) &&
                         read == s->read
                   : r == LITRYN_ERROR_OUT_OF_MEMORY && !now.result);
        litryn_publishing_report_destroy(&now);
        CHECK(state.live_count == held);
        if (made)
        {
            break;
        }
        ++failed;
    }
    CHECK(failed > 20);
    state.fail_on_attempt = 0;
    litryn_publishing_report_destroy(&last);
    CHECK(state.live_count == 0);
    fixture_destroy(&f);
    puts("PASS a graph's declarations: every allocation failure reported, the last graph kept");
    return true;
}

int main(void)
{
    return steps_follow() && failures_keep_the_last() ? 0 : 1;
}
