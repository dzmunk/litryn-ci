/* Library commands through the session's complete publication route: qualified dispatch,
 * isolation, trust and the deterministic text helpers. Each library keeps its own source. */
#include "editor_session.h"
#include "graph_problems.h"
#include "library.h"
#include "native_edit.h"
#include "native_publication.h"
#include "native_scene.h"
#include "session_problems.h"
#include "test.h"
#include "test_live_native.h"
#include <stdio.h>
#include <string.h>

static const char house[] = "\\style(note-text, font-size: 14pt, font-weight: 700)\n"
                            "\\command(note, inputs: (kind: \"Note\"), takes: inline){\n"
                            "  return doc.format({style= 'note-text',\n"
                            "  body = doc.content({doc.text(kind .. ': '), body})})\n"
                            "}\n"
                            "\\command(tag, inputs: (a: string, n: integer)){\n"
                            "  return doc.text(a .. ' / ' .. n .. '%')\n"
                            "}\n";

static const char document[] =
    "\\use(house, file: \"lib/house.litryn\")\n"
    "\n"
    "\\paginate(s){\\house.note(kind: \"Hint\"){Authored body} and \\house.tag(a: \"x\", n: 3).}\n";

static litryn_result open_session(const char *source, const char *library,
                                  test_allocator_state *memory, litryn_editor_session **out,
                                  bool trust)
{
    litryn_live_policy policy = session_policy();
    litryn_result r = litryn_editor_session_create_with_files(
        test_allocator_make(memory), 42, &policy, source, strlen(source), NULL, 0, NULL, out);
    if (r == LITRYN_OK && library)
    {
        r = litryn_editor_session_library_supply(*out, "lib/house.litryn", library,
                                                 strlen(library));
    }
    if (r == LITRYN_OK && trust)
    {
        litryn_editor_command command = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
        litryn_editor_receipt receipt;
        r = litryn_editor_session_execute(*out, &command, &receipt);
    }
    return r;
}

static bool composes_and_generated_text_appears(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(open_session(document, house, &memory, &s, true) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
    if (report.status != LITRYN_OK)
    {
        fprintf(stderr, "status %d outcome %d phase %d: %.*s\n", (int)report.status,
                (int)report.document.outcome, (int)report.phase,
                (int)report.document.runtime.diagnostic_length, report.document.diagnostic);
    }
    CHECK(report.status == LITRYN_OK);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

static bool refusal_kind(const char *source, const char *library, bool trust,
                         litryn_document_outcome outcome, const char *library_name)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(open_session(source, library, &memory, &s, trust) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
    CHECK(report.status != LITRYN_OK);
    CHECK(report.document.outcome == outcome);
    /* The use's row in the source's graph, as the refusal names it. */
    const char *named = "";
    litryn_publishing_report graph = {0};
    litryn_publishing_view view;
    CHECK(litryn_editor_session_publishing(s, report.revision, &graph) == LITRYN_OK &&
          graph.outcome == LITRYN_PUBLISHING_READY &&
          litryn_publishing_get(graph.result, &view) == LITRYN_OK);
    CHECK(report.document.library <= view.use_count);
    if (report.document.library)
    {
        named = view.uses[report.document.library - 1].library;
    }
    CHECK(!strcmp(named, library_name));
    litryn_publishing_report_destroy(&graph);
    /* Located at the document's \\use, never at offsets in the library's own bytes. */
    if (library_name[0])
    {
        CHECK(report.native_has_origin && report.native_origin_start == 0 &&
              report.native_origin_length > 0 && report.native_origin_length < 64);
    }
    litryn_editor_session_destroy(s);
    return true;
}

/* An unknown command publishes, standing in as its bytes, marked (LANGUAGE "Problems and their
 * stand-ins"), and no library's Lua runs for it. */
static bool stands_in(const char *source, const char *library)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(open_session(source, library, &memory, &s, true) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
    CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

static bool commands_refuse_precisely(void)
{
    /* Unqualified access is not given. */
    CHECK(stands_in("\\use(house, file: \"lib/house.litryn\")\n"
                    "\n"
                    "\\paginate(s){\\note{x}}\n",
                    house));
    /* An undeclared qualifier and a deeper path never reach any library. */
    CHECK(stands_in("\\use(house, file: \"lib/house.litryn\")\n"
                    "\n"
                    "\\paginate(s){\\other.note{x}}\n",
                    house));
    CHECK(stands_in("\\use(house, file: \"lib/house.litryn\")\n"
                    "\n"
                    "\\paginate(s){\\a.house.note{x}}\n",
                    house));
    /* A name the library's \\commands do not declare is unknown, before its Lua runs. */
    CHECK(stands_in("\\use(house, file: \"lib/house.litryn\")\n"
                    "\n"
                    "\\paginate(s){\\house.nobody{x}}\n",
                    house));
    /* A library with no setup has no commands. */
    CHECK(stands_in("\\use(house, file: \"lib/house.litryn\")\n"
                    "\n"
                    "\\paginate(s){\\house.note{x}}\n",
                    "\\style(a)\n"));
    /* The library's own failing setup is reported as the library's. */
    CHECK(refusal_kind("\\use(house, file: \"lib/house.litryn\")\n"
                       "\n"
                       "\\paginate(s){\\house.note{x}}\n",
                       "\\command(note, takes: inline){ return body }\n"
                       "\\lua{error('library setup failed')}\n",
                       true, LITRYN_DOCUMENT_SETUP, "house"));
    /* A library's helpers return nothing; a result is refused at its setup, after trust. */
    CHECK(refusal_kind("\\use(house, file: \"lib/house.litryn\")\n"
                       "\n"
                       "\\paginate(s){\\house.note{x}}\n",
                       "\\command(note, takes: inline){ return body }\n\\lua{return 1}\n", true,
                       LITRYN_DOCUMENT_SETUP, "house"));
    return true;
}

static bool isolation_is_per_owner(void)
{
    /* A document's globals never reach a library's call, nor the reverse: fresh VMs. */
    static const char lib[] = "\\command(read){ return doc.text(document_global or 'isolated') }\n"
                              "\\lua{\n"
                              "leaked = 'from library'\n"
                              "\n"
                              "}\n";
    static const char doc[] = "\\use(house, file: \"lib/house.litryn\")\n"
                              "\\command(own){ return doc.text(leaked or 'isolated') }\n"
                              "\\lua{\n"
                              "document_global = 'from document'\n"
                              "\n"
                              "}\n"
                              "\n"
                              "\\paginate(s){\\own \\house.read}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(open_session(doc, lib, &memory, &s, true) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
    CHECK(report.status == LITRYN_OK);
    litryn_editor_session_destroy(s);
    return true;
}

/* A library command's arguments are read in the document, so they reach the document's shared
 * values: the body refuses unless the argument arrives as the value it names. */
static bool library_arguments_read_document_values(void)
{
    static const char library[] = "\\command(check, inputs: (w: length, want: length)){\n"
                                  "  if w ~= want then return nil end\n"
                                  "  return 'Read ' .. doc.show(w, 'mm')\n"
                                  "}\n";
    static const char *sources[] = {"\\use(house, file: \"lib/house.litryn\")\n"
                                    "\\let(w: 9mm)\n"
                                    "\n"
                                    "\\paginate(s){\\house.check(w: w, want: 9mm)}\n",
                                    "\\use(house, file: \"lib/house.litryn\")\n"
                                    "\\let(w: 9mm)\n"
                                    "\n"
                                    "\\paginate(s){\\house.check(w: w, want: 8mm)}\n"};
    for (size_t i = 0; i < 2; ++i)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        CHECK(open_session(sources[i], library, &memory, &s, true) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
        const size_t at = (size_t)(strstr(sources[i], "\\house.check") - sources[i]);
        CHECK(one_problem_says(s, &report, 3037, at, i ? "other than text or content" : NULL));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    puts("PASS a library command's argument reads the document's shared value");
    return true;
}

/* A geometry input names a library's outline by its qualified name, which reaches Lua as written;
 * a name the library lacks is a problem at the call. */
static bool geometry_input_names_a_library_outline(void)
{
    static const char library[] = "\\let(lens: \\ellipse(width: 1in, height: 1in))\n";
    static const char *const shapes[] = {"house.lens", "house.nothing"};
    for (size_t i = 0; i < 2; ++i)
    {
        char source[512];
        snprintf(source, sizeof(source),
                 "\\use(house, file: \"lib/house.litryn\")\n"
                 "\\command(check, inputs: (s: geometry)){\n"
                 "  if doc.show(s) ~= 'house.lens' then return nil end\n"
                 "  return 'Drawn by ' .. doc.show(s)\n"
                 "}\n"
                 "\\paginate(s){\\check(s: %s)}\n",
                 shapes[i]);
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        CHECK(open_session(source, library, &memory, &s, true) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
        const size_t at = (size_t)(strstr(source, "\\check(s: ") - source);
        CHECK(one_problem_says(s, &report, 3038, at, i ? "geometry" : NULL));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    puts("PASS a geometry input names a library's outline");
    return true;
}

/* A \lua island in story text is told at itself with where it belongs, and nothing in it runs. */
static bool misplaced_lua_in_text_is_located(void)
{
    static const char source[] = "\\lua{h = 1}\n"
                                 "\n"
                                 "\\paginate(s){Words \\lua{return 'x'} here.}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(open_session(source, NULL, &memory, &s, true) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
    CHECK(one_problem_says(s, &report, 3321, (size_t)(strstr(source, "\\lua{return") - source),
                           "`\\lua` belongs at the file's root, not in `\\paginate`"));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a \\lua in story text is located at itself and runs nothing");
    return true;
}

static bool helper_refusals_name_the_mistake(void)
{
    static const struct
    {
        const char *call, *message;
    } cases[] = {
        {"doc.show()", "doc.show takes"},
        {"doc.show(1, 2)", "doc.show takes"},
        {"doc.show({})", "shows a string, number"},
        {"doc.show(3 * pt, 'px')", "pt, mm, cm, in or pc"},
        {"doc.show(2, 'mm')", "pt, mm, cm, in or pc"},
        {"doc.show(2 * em)", "needs a font size"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        char source[256];
        CHECK(snprintf(source, sizeof(source),
                       "\\command(c){ return %s }\n"
                       "\n"
                       "\\paginate(s){\\c}\n",
                       cases[i].call) > 0);
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        CHECK(open_session(source, NULL, &memory, &s, true) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
        CHECK(one_problem_says(s, &report, 3199, (size_t)(strstr(source, "\\c}") - source),
                               cases[i].message));
        litryn_editor_session_destroy(s);
    }
    return true;
}

static bool facts_of(litryn_editor_session *s, litryn_vector *out)
{
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
    CHECK(report.status == LITRYN_OK);
    CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 16 * 1048576, out) ==
          LITRYN_OK);
    return true;
}

static bool same_bytes(const litryn_vector *a, const litryn_vector *b)
{
    return a->length == b->length && !memcmp(a->data, b->data, a->length);
}

/* The same session: a library edit changes the dependent with no source revision, and
 * restoring the bytes restores the output exactly, whatever was retained meanwhile. */
static bool library_edit_recomposes_dependents(void)
{
    static const char small[] = "\\style(body, font-size: 10pt)\n";
    static const char large[] = "\\style(body, font-size: 20pt)\n";
    static const char doc[] = "\\use(house, file: \"lib/house.litryn\")\n"
                              "\\paginate(s){\\block(house.body){A paragraph of text.}}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(open_session(doc, small, &memory, &s, false) == LITRYN_OK);
    litryn_vector first = {0}, changed = {0}, restored = {0};
    CHECK(litryn_vector_init(&first, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    CHECK(litryn_vector_init(&changed, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    CHECK(litryn_vector_init(&restored, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    const litryn_u64 revision = litryn_editor_session_state(s).revision;
    CHECK(facts_of(s, &first));
    CHECK(litryn_editor_session_library_supply(s, "lib/house.litryn", large, strlen(large)) ==
          LITRYN_OK);
    CHECK(facts_of(s, &changed));
    CHECK(!same_bytes(&first, &changed));
    CHECK(litryn_editor_session_state(s).revision == revision);
    CHECK(litryn_editor_session_library_supply(s, "lib/house.litryn", small, strlen(small)) ==
          LITRYN_OK);
    CHECK(facts_of(s, &restored));
    CHECK(same_bytes(&first, &restored));
    litryn_vector_destroy(&first);
    litryn_vector_destroy(&changed);
    litryn_vector_destroy(&restored);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* A library's values and typed styles in a session: a library edit and a document edit each
 * compose exactly as a cold session over the same bytes (LANGUAGE "Project-local libraries"). */
static bool library_values_warm_equal_cold(void)
{
    static const char values[] =
        "\\let(rust: (c: 0%, m: 60%, y: 80%, k: 10%), rule: (paint: rust, width: 0.5pt), "
        "edition: \"Autumn\", card: (ink: rust, gap: 6pt))\n"
        "\\style(kicker, caps: small, tracking: 0.05em, color: card.ink, underline: rule)\n";
    static const char edited[] =
        "\\let(rust: (c: 0%, m: 40%, y: 80%, k: 0%), rule: (paint: rust, width: 1pt), "
        "edition: \"Winter\", card: (ink: rust, gap: 6pt))\n"
        "\\style(kicker, caps: small, tracking: 0.1em, color: card.ink, underline: rule)\n";
    static const char doc[] =
        "\\use(house, file: \"lib/house.litryn\")\n"
        "\\style(lead, space-after: house.card.gap, color: house.rust)\n"
        "\\paginate(s){\\block(lead){\\format(house.kicker){\\house.edition}}\n"
        "\n"
        "Body text.}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *warm = NULL, *cold = NULL;
    litryn_vector a = {0}, b = {0};
    CHECK(open_session(doc, values, &memory, &warm, false) == LITRYN_OK);
    CHECK(facts_of(warm, &a));
    litryn_vector_destroy(&a);
    CHECK(litryn_editor_session_library_supply(warm, "lib/house.litryn", edited, strlen(edited)) ==
          LITRYN_OK);
    CHECK(facts_of(warm, &a));
    CHECK(open_session(doc, edited, &memory, &cold, false) == LITRYN_OK);
    CHECK(facts_of(cold, &b));
    CHECK(same_bytes(&a, &b));
    litryn_vector_destroy(&a);
    litryn_vector_destroy(&b);
    litryn_editor_session_destroy(cold);
    /* A document edit over the edited library. */
    const size_t at = (size_t)(strstr(doc, "Body") - doc);
    const litryn_editor_source_change change = {at, at, "More ", 5};
    litryn_editor_command source = {.sequence = 3,
                                    .revision = litryn_editor_session_state(warm).revision,
                                    .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                    .changes = &change,
                                    .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(warm, &source, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(facts_of(warm, &a));
    char changed[sizeof(doc) + 5];
    CHECK(snprintf(changed, sizeof(changed), "%.*sMore %s", (int)at, doc, doc + at) <
          (int)sizeof(changed));
    CHECK(open_session(changed, edited, &memory, &cold, false) == LITRYN_OK);
    CHECK(facts_of(cold, &b));
    CHECK(same_bytes(&a, &b));
    /* Facts are in each session's memory: released before it. */
    litryn_vector_destroy(&a);
    litryn_vector_destroy(&b);
    litryn_editor_session_destroy(cold);
    litryn_editor_session_destroy(warm);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a library's values and typed styles: library and document edits equal cold");
    return true;
}

/* A library's outline shapes a document's frame and is drawn there: a library edit composes as a
 * cold session over the same bytes, and differs from before. */
static bool library_outlines_warm_equal_cold(void)
{
    static const char wide[] = "\\let(lens: \\ellipse(width: 3in, height: 2in))\n";
    static const char narrow[] = "\\let(lens: \\ellipse(width: 2in, height: 2in))\n";
    static const char doc[] =
        "\\use(house, file: \"lib/house.litryn\")\n"
        "\\story(s, through: [f]){Words set inside the library's lens, enough of them to fill "
        "several lines of its shape.}\n"
        "\\page(p, size: a5){\n"
        "  \\house.lens(x: 1in, y: 4in, fill: (r: 200, g: 0, b: 0))\n"
        "  \\frame(f, x: 1in, y: 1in, shape: house.lens)\n"
        "}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *warm = NULL, *cold = NULL;
    litryn_vector first = {0}, a = {0}, b = {0};
    CHECK(open_session(doc, wide, &memory, &warm, false) == LITRYN_OK);
    CHECK(facts_of(warm, &first));
    CHECK(litryn_editor_session_library_supply(warm, "lib/house.litryn", narrow, strlen(narrow)) ==
          LITRYN_OK);
    CHECK(facts_of(warm, &a));
    CHECK(!same_bytes(&first, &a));
    CHECK(open_session(doc, narrow, &memory, &cold, false) == LITRYN_OK);
    CHECK(facts_of(cold, &b));
    CHECK(same_bytes(&a, &b));
    litryn_vector_destroy(&first);
    litryn_vector_destroy(&a);
    litryn_vector_destroy(&b);
    litryn_editor_session_destroy(cold);
    litryn_editor_session_destroy(warm);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a library's outline: a library edit equals cold");
    return true;
}

/* A call of a library's command written before its file is there stands as its bytes. Supplied, the
 * file makes every such call the library's, the headings in it among the text's; one whose command
 * makes other headings, those; one that declares no command of that name makes them bytes again;
 * and a letter after each agrees too. */
static bool library_calls_follow_its_file(void)
{
    static const char aside[] =
        "\\command(aside, takes: blocks, returns: blocks){\n"
        "  return doc.block{align = 'end', body = doc.content{doc.heading{body = 'Made'}, body}}\n"
        "}\n";
    static const char anew[] =
        "\\command(aside, takes: blocks, returns: blocks){\n"
        "  return doc.content{body, doc.heading{body = 'Anew'}, doc.heading{body = 'Made'}}\n"
        "}\n";
    static const char other[] = "\\command(other, takes: blocks, returns: blocks){ return body }\n";
    static const char doc[] = "\\use(house, file: \"lib/house.litryn\")\n"
                              "\\paginate(s){First words.\n\n\\heading{One}\n\n"
                              "\\house.aside{\\heading{Two}}\n\n\\heading{Three}\n\n\\contents}\n";
    static const char *const files[] = {aside, anew, other, aside};
    test_allocator_state memory = {0};
    litryn_editor_session *warm = NULL;
    litryn_u64 sequence = 0;
    CHECK(open_session(doc, NULL, &memory, &warm, false) == LITRYN_OK);
    litryn_vector last = {0};
    CHECK(facts_of(warm, &last));
    char now[sizeof(doc) + 8];
    memcpy(now, doc, sizeof(doc));
    for (size_t i = 0; i < sizeof(files) / sizeof(*files); ++i)
    {
        CHECK(litryn_editor_session_library_supply(warm, "lib/house.litryn", files[i],
                                                   strlen(files[i])) == LITRYN_OK);
        for (int letter = 0; letter < 2; ++letter)
        {
            litryn_editor_receipt receipt;
            if (letter)
            {
                const size_t at = (size_t)(strstr(now, "First") - now) + 5;
                const litryn_editor_source_change change = {at, at, "s", 1};
                const litryn_editor_command edit = {.sequence = ++sequence,
                                                    .revision =
                                                        litryn_editor_session_state(warm).revision,
                                                    .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                                    .changes = &change,
                                                    .count = 1};
                CHECK(litryn_editor_session_execute(warm, &edit, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
                memmove(now + at + 1, now + at, strlen(now + at) + 1);
                now[at] = 's';
            }
            const litryn_editor_command trust = {.sequence = ++sequence,
                                                 .revision =
                                                     litryn_editor_session_state(warm).revision,
                                                 .kind = LITRYN_EDITOR_TRUST};
            CHECK(litryn_editor_session_execute(warm, &trust, &receipt) == LITRYN_OK);
            test_allocator_state fresh = {0};
            litryn_editor_session *cold = NULL;
            litryn_vector a = {0}, b = {0};
            CHECK(open_session(now, files[i], &fresh, &cold, true) == LITRYN_OK);
            CHECK(facts_of(warm, &a) && facts_of(cold, &b));
            CHECK(same_bytes(&a, &b) && !same_bytes(&a, &last));
            litryn_vector_destroy(&b);
            litryn_editor_session_destroy(cold);
            CHECK(!fresh.live_count && !fresh.metadata_error);
            litryn_vector_destroy(&last);
            last = a;
        }
    }
    litryn_vector_destroy(&last);
    litryn_editor_session_destroy(warm);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a call of a library's command stands as its bytes until the library's file has it");
    return true;
}

/* Untrusted: declarations are read and nothing runs. A library's Lua needs the same grant
 * as the document's, and a style-only library needs none. */
static bool trust_covers_used_libraries(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(open_session(document, house, &memory, &s, false) == LITRYN_OK);
    CHECK(!litryn_editor_session_authorized(s));
    litryn_live_report report;
    /* Untrusted it renders, each Lua call a needs-trust stand-in (LANGUAGE §9). */
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
    litryn_publishing_report graph;
    litryn_publishing_view view;
    CHECK(litryn_editor_session_publishing(s, 1, &graph) == LITRYN_OK &&
          litryn_publishing_get(graph.result, &view) == LITRYN_OK && view.use_count == 1);
    const litryn_library_view used = litryn_library_module_view(view.uses[0].module);
    CHECK(litryn_command_manifest_count(used.manifest) == 2);
    litryn_publishing_report_destroy(&graph);
    litryn_editor_session_destroy(s);
    /* A file in the bank that the document does not use cannot withhold authority. */
    CHECK(open_session("\\paginate(s){Plain.}\n", house, &memory, &s, false) == LITRYN_OK);
    CHECK(litryn_editor_session_authorized(s));
    litryn_editor_session_destroy(s);
    CHECK(open_session("\\use(h, file: \"lib/house.litryn\")\n"
                       "\n"
                       "\\paginate(s){Plain.}\n",
                       "\\style(a)\n", &memory, &s, false) == LITRYN_OK);
    CHECK(litryn_editor_session_authorized(s));
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    litryn_editor_session_destroy(s);
    /* A library of value: commands holds no Lua either. */
    CHECK(open_session("\\use(h, file: \"lib/house.litryn\")\n"
                       "\n"
                       "\\paginate(s){Plain.}\n",
                       "\\command(gutter, inputs: (n: 1), value: n * 4.5mm)\n", &memory, &s,
                       false) == LITRYN_OK);
    CHECK(litryn_editor_session_authorized(s));
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    litryn_editor_session_destroy(s);
    return true;
}

/* A library's Lua may generate maths: the session adds the maths face for it, as the CLI does, so
 * a document with no maths or Lua of its own sets the maths its library's command returns. */
static bool library_lua_generates_maths(void)
{
    litryn_vector stix;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &stix));
    const litryn_live_native_policy saved = session_native;
    session_native.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(open_session("\\use(house, file: \"lib/house.litryn\")\n"
                       "\n"
                       "\\paginate(s){Area \\house.area.}\n",
                       "\\command(area){ return doc.math('\\\\pi r^2') }\n", &memory, &s,
                       true) == LITRYN_OK);
    litryn_vector facts = {0};
    CHECK(facts_of(s, &facts));
    litryn_vector_destroy(&facts);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native = saved;
    litryn_vector_destroy(&stix);
    puts("PASS a library's Lua generating maths composes with the maths face");
    return true;
}

/* A colour input's name is the document's, even where a library's Lua passes it on beside its own
 * name of the same spelling (LANGUAGE §12 "Inputs", "Names"): the call composes as source
 * writing both names does (test_generated_tables compares their PDFs, which carry the colours). */
static bool colour_inputs_keep_the_callers_names(void)
{
    static const char library[] =
        "\\let(ink: (r: 200, g: 0, b: 0))\n"
        "\\command(swatch, inputs: (tone: color, dash: list)){\n"
        "  return doc.content{doc.color{color = tone, body = 'a'}, ' ', doc.color{color = 'ink', "
        "body = doc.show(dash[1])}}\n"
        "}\n";
    static const char called[] = "\\use(house, file: \"lib/house.litryn\")\n"
                                 "\\let(ink: (r: 0, g: 0, b: 200), gaps: [1pt, 2pt])\n"
                                 "\n"
                                 "\\paginate(s){\\house.swatch(tone: ink, dash: gaps)}\n";
    static const char written[] = "\\use(house, file: \"lib/house.litryn\")\n"
                                  "\\let(ink: (r: 0, g: 0, b: 200), gaps: [1pt, 2pt])\n"
                                  "\n"
                                  "\\paginate(s){\\color(ink){a} \\color(house.ink){1pt}}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *a = NULL, *b = NULL;
    litryn_vector x = {0}, y = {0};
    CHECK(open_session(called, library, &memory, &a, true) == LITRYN_OK);
    CHECK(open_session(written, library, &memory, &b, true) == LITRYN_OK);
    CHECK(facts_of(a, &x));
    CHECK(facts_of(b, &y));
    if (!same_bytes(&x, &y))
        fprintf(stderr, "called:\n%.*s\nwritten:\n%.*s\n", (int)x.length, (const char *)x.data,
                (int)y.length, (const char *)y.data);
    CHECK(same_bytes(&x, &y));
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    /* The document's list edited: the call composes as a cold session over the new bytes. */
    const size_t at = (size_t)(strstr(called, "1pt") - called);
    const litryn_editor_source_change change = {at, at + 1, "4", 1};
    litryn_editor_command source = {.sequence = 3,
                                    .revision = litryn_editor_session_state(a).revision,
                                    .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                    .changes = &change,
                                    .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(a, &source, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(facts_of(a, &x));
    char edited[sizeof(called)];
    memcpy(edited, called, sizeof(called));
    edited[at] = '4';
    litryn_editor_session *cold = NULL;
    CHECK(open_session(edited, library, &memory, &cold, true) == LITRYN_OK);
    CHECK(facts_of(cold, &y));
    CHECK(same_bytes(&x, &y));
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(cold);
    litryn_editor_session_destroy(b);
    litryn_editor_session_destroy(a);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a colour input keeps the caller's name in a library's Lua; a list edit equals cold");
    return true;
}

/* A library's list passed to the document's own command (LANGUAGE §12 "Names"): its items read
 * the library's values, as the same list written out does; a library edit of it equals a cold
 * session; a library value of another kind is a type error. */
static bool library_list_reaches_a_document_call(void)
{
    static const char library[] =
        "\\let(gap: 1.5pt, marks: [gap, 3pt], tone: (r: 1, g: 2, b: 3))\n";
    static const char edited[] = "\\let(gap: 2.5pt, marks: [gap, 3pt], tone: (r: 1, g: 2, b: 3))\n";
    static const char called[] = "\\use(house, file: \"lib/house.litryn\")\n"
                                 "\\command(first, inputs: (dash: list)){ doc.show(dash[1]) }\n"
                                 "\n"
                                 "\\paginate(s){Mark \\first(dash: house.marks).}\n";
    static const char written[] = "\\use(house, file: \"lib/house.litryn\")\n"
                                  "\\command(first, inputs: (dash: list)){ doc.show(dash[1]) }\n"
                                  "\n"
                                  "\\paginate(s){Mark \\first(dash: [1.5pt, 3pt]).}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *a = NULL, *b = NULL, *cold = NULL;
    litryn_vector x = {0}, y = {0};
    CHECK(open_session(called, library, &memory, &a, true) == LITRYN_OK);
    CHECK(open_session(written, library, &memory, &b, true) == LITRYN_OK);
    CHECK(facts_of(a, &x));
    CHECK(facts_of(b, &y));
    CHECK(same_bytes(&x, &y));
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    CHECK(litryn_editor_session_library_supply(a, "lib/house.litryn", edited, strlen(edited)) ==
          LITRYN_OK);
    CHECK(facts_of(a, &x));
    CHECK(open_session(called, edited, &memory, &cold, true) == LITRYN_OK);
    CHECK(facts_of(cold, &y));
    CHECK(same_bytes(&x, &y));
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(cold);
    litryn_editor_session_destroy(b);
    litryn_editor_session_destroy(a);
    static const char wrong[] = "\\use(house, file: \"lib/house.litryn\")\n"
                                "\\command(first, inputs: (dash: list)){ doc.show(dash[1]) }\n"
                                "\n"
                                "\\paginate(s){Mark \\first(dash: house.tone).}\n";
    CHECK(open_session(wrong, library, &memory, &a, true) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(a, &report) == LITRYN_OK);
    /* Located at the call, as every argument of the wrong type is. */
    CHECK(one_problem_says(a, &report, 3038, (size_t)(strstr(wrong, "\\first(dash") - wrong),
                           "option `dash`"));
    litryn_editor_session_destroy(a);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a library's list reaches a document's call, reading the library's values; a "
         "library edit equals cold");
    return true;
}

/* A library's list as a line's dash and a table's column widths (LANGUAGE §12 "Names"): read
 * in the library's bytes and names, each composes as the same list written out does (and not as
 * another); a library edit equals a cold session and the edited list written out; a list of the
 * wrong length is refused at the name the document writes. */
static bool library_list_in_dash_and_widths(void)
{
    static const char library[] = "\\let(gap: 1.5pt, beat: [gap, 3pt], widths: [1in, 1fr])\n";
    static const char edited[] = "\\let(gap: 2.5pt, beat: [gap, 3pt], widths: [1in, 1fr])\n";
    static const char called[] =
        "\\use(house, file: \"lib/house.litryn\")\n"
        "\\page(p, width: 5in, height: 4in){\\line(x: 1in, y: 0.5in, to: (x: 3in, y: 0.5in), "
        "stroke: (paint: black, width: 1pt, dash: house.beat))}\n"
        "\\paginate(s){\\table(column-widths: house.widths, row-rule: (width: 0.5pt, dash: "
        "house.beat)){\\row{a | b}\\row{c | d}}}\n";
    static const char written[] =
        "\\use(house, file: \"lib/house.litryn\")\n"
        "\\page(p, width: 5in, height: 4in){\\line(x: 1in, y: 0.5in, to: (x: 3in, y: 0.5in), "
        "stroke: (paint: black, width: 1pt, dash: [1.5pt, 3pt]))}\n"
        "\\paginate(s){\\table(column-widths: [1in, 1fr], row-rule: (width: 0.5pt, dash: [1.5pt, "
        "3pt])){\\row{a | b}\\row{c | d}}}\n";
    static const char *const others[] = {
        "\\use(house, file: \"lib/house.litryn\")\n"
        "\\page(p, width: 5in, height: 4in){\\line(x: 1in, y: 0.5in, to: (x: 3in, y: 0.5in), "
        "stroke: (paint: black, width: 1pt, dash: [2.5pt, 3pt]))}\n"
        "\\paginate(s){\\table(column-widths: [1in, 1fr], row-rule: (width: 0.5pt, dash: [2.5pt, "
        "3pt])){\\row{a | b}\\row{c | d}}}\n",
        "\\use(house, file: \"lib/house.litryn\")\n"
        "\\page(p, width: 5in, height: 4in){\\line(x: 1in, y: 0.5in, to: (x: 3in, y: 0.5in), "
        "stroke: (paint: black, width: 1pt, dash: [1.5pt, 3pt]))}\n"
        "\\paginate(s){\\table(column-widths: [2in, 1fr], row-rule: (width: 0.5pt, dash: [1.5pt, "
        "3pt])){\\row{a | b}\\row{c | d}}}\n"};
    test_allocator_state memory = {0};
    litryn_editor_session *a = NULL, *b = NULL, *cold = NULL;
    litryn_vector x = {0}, y = {0};
    CHECK(open_session(called, library, &memory, &a, false) == LITRYN_OK);
    CHECK(open_session(written, library, &memory, &b, false) == LITRYN_OK);
    CHECK(facts_of(a, &x));
    CHECK(facts_of(b, &y));
    CHECK(same_bytes(&x, &y));
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(b);
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); ++i)
    {
        CHECK(open_session(others[i], library, &memory, &b, false) == LITRYN_OK);
        CHECK(facts_of(b, &y));
        CHECK(!same_bytes(&x, &y));
        litryn_vector_destroy(&y);
        litryn_editor_session_destroy(b);
    }
    litryn_vector_destroy(&x);
    CHECK(litryn_editor_session_library_supply(a, "lib/house.litryn", edited, strlen(edited)) ==
          LITRYN_OK);
    CHECK(facts_of(a, &x));
    CHECK(open_session(called, edited, &memory, &cold, false) == LITRYN_OK);
    CHECK(facts_of(cold, &y));
    CHECK(same_bytes(&x, &y));
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(cold);
    CHECK(open_session(others[0], library, &memory, &cold, false) == LITRYN_OK);
    CHECK(facts_of(cold, &y));
    CHECK(same_bytes(&x, &y)); /* The edit reads as the edited list written out. */
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(cold);
    litryn_editor_session_destroy(a);
    static const char three[] = "\\use(house, file: \"lib/house.litryn\")\n"
                                "\\paginate(s){\\table(column-widths: house.widths){\\row{a | b | "
                                "c}}}\n";
    CHECK(open_session(three, library, &memory, &a, false) == LITRYN_OK);
    litryn_live_report report;
    /* The table, a call in text, stands as its bytes, its problem listed at the name (LANGUAGE
     * "Problems and their stand-ins"). */
    CHECK(litryn_editor_session_prepare(a, &report) == LITRYN_OK && report.status == LITRYN_OK);
    litryn_editor_problem listed[4];
    CHECK(litryn_editor_session_problems_from(a, 0, listed, 4) == 1 &&
          listed[0].from == (size_t)(strstr(three, "house.widths") - three));
    litryn_editor_session_destroy(a);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a library's list is a line's dash and a table's column widths, as written out; a "
         "library edit equals cold; a wrong length is a problem at its name");
    return true;
}

/* A session of `source` with the house library and a first library declaring Press Blue. */
static litryn_result open_box(const char *source, const char *library, test_allocator_state *memory,
                              litryn_editor_session **out)
{
    static const char first[] = "\\let(blue: (spot: \"Press Blue\", fallback: (c: 100%, m: 50%, "
                                "y: 0%, k: 0%)))\n";
    litryn_result r = open_session(source, library, memory, out, false);
    if (r == LITRYN_OK)
    {
        r = litryn_editor_session_library_supply(*out, "lib/first.litryn", first, strlen(first));
    }
    return r;
}

/* The session's PDF, which states each spot ink by its name where facts state none. */
static bool pdf_of(litryn_editor_session *s, litryn_vector *out)
{
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
    CHECK(report.status == LITRYN_OK);
    CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                      16 * 1048576, false, out) == LITRYN_OK);
    return true;
}

/* A library's style's paragraph box (LANGUAGE §6, D8), read in the library's own names: its
 * fill, a spot ink's edge, inset, corner and box-width, a `for: \quote` style, one property the
 * block's own option overrides and a document style built on it, each as the same styles written
 * in the document with the library's values, though the document's `rust` differs and two spots
 * of its own come before the library's; a library edit
 * equals cold and the edited values written out. */
static bool library_box_styles(void)
{
#define BOX_STYLES(p) \
    "\\let(" p "rust: (r: 180, g: 80, b: 40), " p "gap: 4pt, " p \
    "ink: (spot: \"Press Blue\", fallback: (c: 100%, m: 50%, y: 0%, k: 0%)), " p \
    "press: (spot: \"Press Red\", fallback: (c: 0%, m: 90%, y: 80%, k: 0%)))\n" \
    "\\let(" p "fine-rule: (paint: " p "press, width: 0.5pt))\n" \
    "\\style(" p "boxed, fill: " p "rust, inset: " p "gap, corner: 2pt, stroke: (top: " p \
    "fine-rule, bottom: " p "rust))\n" \
    "\\style(" p "edged, stroke: (paint: " p "ink, width: 1pt), box-width: text)\n" \
    "\\style(" p "qbox, for: \\quote, fill: " p "press, inset: " p "gap)\n"
/* The document's two spots and a first library's Press Blue are listed before the house's, so a
 * house spot's place in the document is not its place in the library. */
#define BOX_DOC \
    "\\let(rust: (r: 0, g: 0, b: 200), dink: (spot: \"Doc Green\", fallback: (c: 100%, m: 0%, " \
    "y: 100%, k: 0%)), dgold: (spot: \"Doc Gold\", fallback: (c: 0%, m: 20%, y: 100%, k: 0%)))\n" \
    "\\use(first, file: \"lib/first.litryn\")\n"
#define BOX_TEXT(p) \
    "\\style(dbox, fill: dink, stroke: (paint: dgold, width: 1pt))\n" \
    "\\style(mine, base: " p "boxed, fill: (r: 0, g: 200, b: 0))\n" \
    "\\paginate(s){\n\\block(dbox){Before.}\n\n\\block(" p "boxed){Boxed.}\n\n\\block(" p \
    "edged){Edged.}\n\n\\quote{Quoted.}\n\n\\block(" p \
    "boxed, corner: 5pt){Own corner.}\n\n\\block(mine){Mine.}\n}\n"
    static const char library[] = BOX_STYLES("");
    static const char edited[] =
        "\\let(rust: (r: 20, g: 80, b: 140), gap: 6pt, ink: (spot: \"Press Blue\", fallback: (c: "
        "100%, m: 50%, y: 0%, k: 0%)), press: (spot: \"Press Red\", fallback: (c: 0%, m: 90%, y: "
        "80%, k: 0%)))\n"
        "\\let(fine-rule: (paint: press, width: 0.5pt))\n"
        "\\style(boxed, fill: rust, inset: gap, corner: 2pt, stroke: (top: "
        "fine-rule, bottom: rust))\n"
        "\\style(edged, stroke: (paint: ink, width: 1pt), box-width: text)\n"
        "\\style(qbox, for: \\quote, fill: press, inset: gap)\n";
    static const char called[] =
        BOX_DOC "\\use(house, file: \"lib/house.litryn\")\n" BOX_TEXT("house.");
    static const char written[] =
        BOX_DOC "\\use(house, file: \"lib/house.litryn\")\n" BOX_STYLES("l") BOX_TEXT("l");
    /* The edit written out, and the document's own rust in the library's place (a control). */
    static const char *const others[] = {
        BOX_DOC
        "\\use(house, file: \"lib/house.litryn\")\n"
        "\\let(lrust: (r: 20, g: 80, b: 140), lgap: 6pt, link: (spot: \"Press Blue\", fallback: "
        "(c: 100%, m: 50%, y: 0%, k: 0%)), lpress: (spot: \"Press Red\", fallback: (c: 0%, m: 90%, "
        "y: 80%, k: 0%)))\n"
        "\\let(lhair: (paint: lpress, width: 0.5pt))\n"
        "\\style(lboxed, fill: lrust, inset: lgap, corner: 2pt, stroke: (top: lhair, bottom: "
        "lrust))\n"
        "\\style(ledged, stroke: (paint: link, width: 1pt), box-width: text)\n"
        "\\style(lqbox, for: \\quote, fill: lpress, inset: lgap)\n" BOX_TEXT("l"),
        BOX_DOC
        "\\use(house, file: \"lib/house.litryn\")\n"
        "\\let(lgap: 4pt, link: (spot: \"Press Blue\", fallback: (c: 100%, m: 50%, y: 0%, k: "
        "0%)), lpress: (spot: \"Press Red\", fallback: (c: 0%, m: 90%, y: 80%, k: 0%)))\n"
        "\\let(lhair: (paint: lpress, width: 0.5pt))\n"
        "\\style(lboxed, fill: rust, inset: lgap, corner: 2pt, stroke: (top: lhair, bottom: "
        "rust))\n"
        "\\style(ledged, stroke: (paint: link, width: 1pt), box-width: text)\n"
        "\\style(lqbox, for: \\quote, fill: rust, inset: lgap)\n" BOX_TEXT("l")};
#undef BOX_STYLES
#undef BOX_DOC
#undef BOX_TEXT
    test_allocator_state memory = {0};
    litryn_editor_session *a = NULL, *b = NULL, *cold = NULL;
    litryn_vector x = {0}, y = {0};
    CHECK(open_box(called, library, &memory, &a) == LITRYN_OK);
    CHECK(open_box(written, library, &memory, &b) == LITRYN_OK);
    CHECK(facts_of(a, &x));
    CHECK(facts_of(b, &y));
    CHECK(same_bytes(&x, &y));
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    CHECK(pdf_of(a, &x));
    CHECK(pdf_of(b, &y));
    CHECK(same_bytes(&x, &y)); /* Each house spot is the document's of its name. */
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    CHECK(facts_of(a, &x));
    litryn_editor_session_destroy(b);
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); ++i)
    {
        CHECK(open_box(others[i], library, &memory, &b) == LITRYN_OK);
        CHECK(facts_of(b, &y));
        CHECK(!same_bytes(&x, &y));
        litryn_vector_destroy(&y);
        litryn_editor_session_destroy(b);
    }
    litryn_vector_destroy(&x);
    CHECK(litryn_editor_session_library_supply(a, "lib/house.litryn", edited, strlen(edited)) ==
          LITRYN_OK);
    CHECK(facts_of(a, &x));
    CHECK(open_box(called, edited, &memory, &cold) == LITRYN_OK);
    CHECK(facts_of(cold, &y));
    CHECK(same_bytes(&x, &y));
    litryn_vector_destroy(&y);
    {
        litryn_vector p = {0}, q = {0};
        CHECK(pdf_of(a, &p));
        CHECK(pdf_of(cold, &q));
        CHECK(same_bytes(&p, &q));
        litryn_vector_destroy(&p);
        litryn_vector_destroy(&q);
    }
    litryn_editor_session_destroy(cold);
    CHECK(open_box(others[0], edited, &memory, &cold) == LITRYN_OK);
    CHECK(facts_of(cold, &y));
    CHECK(same_bytes(&x, &y)); /* The edit reads as the edited values written out. */
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(cold);
    litryn_editor_session_destroy(a);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a library style's paragraph box reads the library's names, as written out; a "
         "library edit equals cold");
    return true;
}

/* A library's style on a frame, a drawn shape and an artwork's frame, and its `for: \\frame` style
 * (LANGUAGE §6, §9, D8): fill, stroke (one line, or by edge on a rectangle) and corner read in
 * the library's own names, its spot ink the document's of its name, an object's own option and a
 * document `for:` style above it, and a document style built on it, each as the same styles written
 * in the document with the library's values, though the document's `rust` differs; a library edit
 * equals cold and the edited values written out. */
static bool library_object_styles(void)
{
#define OBJECT_STYLES(p, rust) \
    "\\let(" p "ink: (spot: \"Press Blue\", fallback: (c: 100%, m: 50%, y: 0%, k: 0%)))\n" \
    "\\style(" p "card, fill: " rust ", stroke: (paint: " p "ink, width: 2pt), corner: 4pt)\n" \
    "\\style(" p "edged, stroke: (top: (paint: " p "ink, width: 1pt), bottom: " rust "))\n" \
    "\\style(" p "boxes, for: \\frame, fill: " p "ink)\n"
#define OBJECT_DOC "\\let(rust: (r: 0, g: 0, b: 200))\n\\use(first, file: \"lib/first.litryn\")\n"
#define OBJECT_TEXT(p) \
    "\\style(mine, base: " p "card, corner: 1pt)\n" \
    "\\artwork(tag){\\frame(t, x: 0in, y: 0in, width: 1in, height: 0.4in, style: " p \
    "card){Tag}}\n" \
    "\\page(p, width: 5in, height: 5in){\\rectangle(x: 0.2in, y: 0.2in, width: 1in, height: 1in, " \
    "style: " p "card)\n\\rectangle(x: 1.4in, y: 0.2in, width: 1in, height: 1in, style: " p \
    "edged)\n\\ellipse(x: 2.6in, y: 0.2in, width: 1in, height: 1in, style: " p \
    "card, fill: black)\n\\rectangle(x: 3.8in, y: 0.2in, width: 1in, height: 1in, style: mine)\n" \
    "\\frame(f, x: 0.2in, y: 2in, width: 1in, height: 1in, style: " p "card){Card}\n" \
    "\\frame(g, x: 1.4in, y: 2in, width: 1in, height: 1in){Plain}\n" \
    "\\tag(x: 2.6in, y: 2in)}\n"
    static const char library[] = OBJECT_STYLES("", "(r: 180, g: 80, b: 40)");
    static const char edited[] = OBJECT_STYLES("", "(r: 20, g: 80, b: 140)");
    static const char called[] =
        OBJECT_DOC "\\use(house, file: \"lib/house.litryn\")\n" OBJECT_TEXT("house.");
    static const char written[] = OBJECT_DOC
        "\\use(house, file: \"lib/house.litryn\")\n" OBJECT_STYLES("l", "(r: 180, g: 80, b: 40)")
            OBJECT_TEXT("l");
    static const char edited_written[] = OBJECT_DOC
        "\\use(house, file: \"lib/house.litryn\")\n" OBJECT_STYLES("l", "(r: 20, g: 80, b: 140)")
            OBJECT_TEXT("l");
    /* The document's own rust in the library's place: a control. */
    static const char control[] = OBJECT_DOC
        "\\use(house, file: \"lib/house.litryn\")\n" OBJECT_STYLES("l", "rust") OBJECT_TEXT("l");
#undef OBJECT_STYLES
#undef OBJECT_DOC
#undef OBJECT_TEXT
    /* Each session its own allocator: one's bookkeeping holds a session with text in frames. */
    test_allocator_state memory = {0}, other = {0};
    litryn_editor_session *a = NULL, *b = NULL;
    litryn_vector x = {0}, y = {0};
    CHECK(open_box(called, library, &memory, &a) == LITRYN_OK);
    CHECK(open_box(written, library, &other, &b) == LITRYN_OK);
    CHECK(facts_of(a, &x));
    CHECK(facts_of(b, &y));
    CHECK(same_bytes(&x, &y));
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    CHECK(pdf_of(b, &y));
    CHECK(pdf_of(a, &x));
    CHECK(same_bytes(&x, &y)); /* The house spot is the document's of its name. */
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(b);
    CHECK(facts_of(a, &x));
    CHECK(open_box(control, library, &other, &b) == LITRYN_OK);
    CHECK(facts_of(b, &y));
    CHECK(!same_bytes(&x, &y));
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(b);
    CHECK(litryn_editor_session_library_supply(a, "lib/house.litryn", edited, strlen(edited)) ==
          LITRYN_OK);
    CHECK(facts_of(a, &x));
    CHECK(open_box(called, edited, &other, &b) == LITRYN_OK);
    CHECK(facts_of(b, &y));
    CHECK(same_bytes(&x, &y));
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(b);
    CHECK(open_box(edited_written, edited, &other, &b) == LITRYN_OK);
    CHECK(facts_of(b, &y));
    CHECK(same_bytes(&x, &y)); /* The edit reads as the edited values written out. */
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(b);
    litryn_editor_session_destroy(a);
    /* A stroke by edge is a box's: on an ellipse it is a problem at the style's name, the
     * option left out (LANGUAGE "Problems and their stand-ins"). */
    static const char ellipse[] = "\\use(house, file: \"lib/house.litryn\")\n"
                                  "\\page(p, width: 3in, height: 3in){\\ellipse(width: 1in, "
                                  "height: 1in, style: house.edged)}\n";
    CHECK(open_box(ellipse, library, &memory, &a) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(a, &report) == LITRYN_OK && report.status == LITRYN_OK);
    litryn_editor_problem problem;
    const size_t at = (size_t)(strstr(ellipse, "house.edged") - ellipse);
    CHECK(litryn_editor_session_problems_from(a, 0, &problem, 1) == 1 &&
          problem.code < LITRYN_PUBLISHING_WARNING_BASE && problem.from <= at &&
          problem.to >= at + strlen("house.edged"));
    litryn_editor_session_destroy(a);
    CHECK(!memory.live_count && !memory.metadata_error && !other.live_count &&
          !other.metadata_error);
    puts("PASS a library style's fill, stroke and corner on frames and shapes read the library's "
         "names, as written out; a library edit equals cold");
    return true;
}

/* A library's style's other object properties (LANGUAGE §6, §9, D8): a frame's columns, gutter
 * and inset, a drawn shape's overprint, a group's opacity, blend, shadow, glow and feather, and the
 * wrap options (a library's wrap with the shape's own gap, the shape's own wrap with a library's
 * gap), each read in the library's names, as the same styles written in the document with the
 * library's values though the document's own `gap`, `pad` and `ink` differ; a library edit equals
 * cold; an inset by side on a frame, `fill` overprint on a line and a side towards the spine with
 * no binding refuse at the style's name; a style applying nothing to its object refuses at its
 * name (3280). */
static bool lua_option_graph(const char *doc, const char *library, bool trust,
                             test_allocator_state *memory, litryn_editor_session **s,
                             litryn_publishing_report *graph);

static bool library_object_properties(void)
{
#define OBJECT_PROPERTIES(p, gap, red, opacity) \
    "\\let(" p "gap: " gap ", " p "pad: 4pt, " p "ink: (r: " red ", g: 30, b: 30))\n" \
    "\\style(" p "cols, columns: 2, gutter: " p "gap, inset: " p "pad)\n" \
    "\\style(" p "over, overprint: fill)\n" \
    "\\style(" p "look, opacity: " opacity ", blend: multiply, shadow: (paint: " p \
    "ink, offset: (x: 3pt, y: 3pt), blur: 0pt), feather: 2pt)\n" \
    "\\style(" p "halo, glow: (paint: " p "ink, blur: 2pt))\n" \
    "\\style(" p "wrapped, wrap: bounds, wrap-gap: " p "pad, wrap-side: left)\n" \
    "\\style(" p "gapped, wrap-gap: " p "gap)\n" \
    "\\style(" p "walls, wrap: bounds)\n"
#define WORDS \
    "Words run on and on across the columns of this frame, and on again, so that each line " \
    "shows where the text may stand and where it may not. "
#define OBJECT_PAGE(p) \
    "\\let(gap: 1in, pad: 0.5in, ink: (r: 0, g: 0, b: 200))\n" \
    "\\use(house, file: \"lib/house.litryn\")\n" \
    "\\story(s, through: [f]){" WORDS WORDS "}\n" \
    "\\story(w, through: [g]){" WORDS WORDS WORDS WORDS WORDS WORDS "}\n" \
    "\\page(p, width: 8in, height: 10in){\n" \
    "\\frame(f, x: 0.5in, y: 0.5in, width: 4in, height: 2in, style: " p "cols)\n" \
    "\\rectangle(x: 5in, y: 0.5in, width: 1in, height: 1in, fill: (r: 0, g: 100, b: 0), " \
    "style: " p "over)\n" \
    "\\group(style: " p "look){\\rectangle(x: 6.5in, y: 0.5in, width: 1in, height: 1in, " \
    "fill: (r: 0, g: 0, b: 0))}\n" \
    "\\group(style: " p "halo){\\ellipse(x: 5in, y: 2in, width: 1in, height: 1in, " \
    "fill: (r: 0, g: 0, b: 0))}\n" \
    "\\frame(g, x: 0.5in, y: 3in, width: 7in, height: 6.5in)\n" \
    "\\rectangle(x: 0.5in, y: 3.5in, width: 1in, height: 0.5in, fill: (r: 0, g: 0, b: 90), " \
    "style: " p "wrapped)\n" \
    "\\rectangle(x: 3in, y: 4.5in, width: 1in, height: 0.5in, fill: (r: 0, g: 0, b: 90), " \
    "wrap: bounds, style: " p "gapped)\n" \
    "\\rectangle(x: 5in, y: 6in, width: 1in, height: 0.5in, fill: (r: 0, g: 0, b: 90), " \
    "wrap-gap: 2mm, style: " p "walls)\n" \
    "}\n"
    static const char library[] = OBJECT_PROPERTIES("", "0.25in", "200", "50%");
    static const char edited[] = OBJECT_PROPERTIES("", "0.4in", "120", "75%");
    static const char called[] = OBJECT_PAGE("house.");
    static const char written[] = OBJECT_PROPERTIES("l", "0.25in", "200", "50%") OBJECT_PAGE("l");
    static const char edited_written[] =
        OBJECT_PROPERTIES("l", "0.4in", "120", "75%") OBJECT_PAGE("l");
    /* The document's own gap, pad and ink in the library's place: a control. */
    static const char control[] =
        "\\style(lcols, columns: 2, gutter: gap, inset: pad)\n"
        "\\style(lover, overprint: fill)\n"
        "\\style(llook, opacity: 50%, blend: multiply, shadow: (paint: ink, offset: (x: 3pt, y: "
        "3pt), blur: 0pt), feather: 2pt)\n"
        "\\style(lhalo, glow: (paint: ink, blur: 2pt))\n"
        "\\style(lwrapped, wrap: bounds, wrap-gap: pad, wrap-side: left)\n"
        "\\style(lgapped, wrap-gap: gap)\n"
        "\\style(lwalls, wrap: bounds)\n" OBJECT_PAGE("l");
#undef OBJECT_PROPERTIES
#undef WORDS
#undef OBJECT_PAGE
    test_allocator_state memory = {0}, other = {0};
    litryn_editor_session *a = NULL, *b = NULL;
    litryn_vector x = {0}, y = {0};
    CHECK(open_session(called, library, &memory, &a, false) == LITRYN_OK);
    {
        /* What each object reads, as the library read it. */
        litryn_publishing_report graph = {0};
        CHECK(litryn_editor_session_publishing(a, litryn_editor_session_state(a).revision,
                                               &graph) == LITRYN_OK);
        CHECK(graph.outcome == LITRYN_PUBLISHING_READY);
        litryn_publishing_view v;
        CHECK(litryn_publishing_get(graph.result, &v) == LITRYN_OK);
        CHECK(v.warning_count == 0);
        CHECK(litryn_publishing_frame_at(v.order, 0).definition->columns == 2 &&
              litryn_publishing_frame_at(v.order, 0)
                      .definition->lengths[LITRYN_PUBLISHING_GUTTER]
                      .absolute.numerator == 1 &&
              litryn_publishing_frame_at(v.order, 0)
                      .definition->lengths[LITRYN_PUBLISHING_GUTTER]
                      .absolute.denominator == 4 &&
              !litryn_publishing_frame_at(v.order, 0)
                   .definition->origins[LITRYN_PUBLISHING_GUTTER]
                   .length &&
              litryn_publishing_frame_at(v.order, 0)
                      .definition->lengths[LITRYN_PUBLISHING_INSET]
                      .absolute.numerator == 1 &&
              litryn_publishing_frame_at(v.order, 0)
                      .definition->lengths[LITRYN_PUBLISHING_INSET]
                      .absolute.denominator == 18);
        CHECK(v.graphics[0].overprint == LITRYN_PUBLISHING_FILLED &&
              !v.graphics[0].overprint_binding.length);
        size_t groups = 0;
        for (size_t i = 0; i < v.node_count; ++i)
        {
            const litryn_publishing_effect *e = litryn_publishing_node_effect(&v, &v.nodes[i]);
            if (v.nodes[i].kind != LITRYN_PUBLISHING_NODE_GROUP)
            {
                continue;
            }
            CHECK(groups != 0 ||
                  (e->has_opacity && e->opacity.numerator == 1 && e->opacity.denominator == 2 &&
                   !e->opacity_binding.length && e->blend == LITRYN_PUBLISHING_BLEND_MULTIPLY &&
                   e->shade[LITRYN_PUBLISHING_SHADOW].present &&
                   e->shade[LITRYN_PUBLISHING_SHADOW].hard &&
                   e->shade[LITRYN_PUBLISHING_SHADOW].rgb[0] == 200 && e->has_feather));
            CHECK(groups != 1 || (e->shade[LITRYN_PUBLISHING_GLOW].present &&
                                  e->shade[LITRYN_PUBLISHING_GLOW].rgb[0] == 200 &&
                                  !e->shade[LITRYN_PUBLISHING_SHADOW].present));
            ++groups;
        }
        CHECK(groups == 2);
        /* The wrapped rectangles: the library's wrap, gap and side; the shape's own wrap with the
         * library's gap; the library's wrap with the shape's own gap. */
        const litryn_publishing_wrap *w = litryn_publishing_shape_wrap(&v, &v.graphics[3]);
        CHECK(w->kind == LITRYN_PUBLISHING_WRAP_BOUNDS && w->side == LITRYN_PUBLISHING_WRAP_LEFT &&
              w->gap.v[0].absolute.numerator == 1 && w->gap.v[0].absolute.denominator == 18 &&
              !w->binding.length);
        w = litryn_publishing_shape_wrap(&v, &v.graphics[4]);
        CHECK(w->kind == LITRYN_PUBLISHING_WRAP_BOUNDS && w->binding.length &&
              w->gap.v[0].absolute.numerator == 1 && w->gap.v[0].absolute.denominator == 4);
        w = litryn_publishing_shape_wrap(&v, &v.graphics[5]);
        CHECK(w->kind == LITRYN_PUBLISHING_WRAP_BOUNDS && !w->binding.length &&
              w->gap_binding.length);
        litryn_publishing_report_destroy(&graph);
    }
    CHECK(open_session(written, library, &other, &b, false) == LITRYN_OK);
    CHECK(facts_of(a, &x));
    CHECK(facts_of(b, &y));
    CHECK(same_bytes(&x, &y));
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    CHECK(pdf_of(a, &x));
    CHECK(pdf_of(b, &y));
    CHECK(same_bytes(&x, &y));
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(b);
    CHECK(open_session(control, library, &other, &b, false) == LITRYN_OK);
    CHECK(facts_of(a, &x));
    CHECK(facts_of(b, &y));
    CHECK(!same_bytes(&x, &y));
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(b);
    litryn_editor_session_destroy(a);
    /* A library edit: the gutter, the wrap's gap, the shadow's and glow's ink and the opacity
     * follow, facts and PDF as cold and as written out, and back, with plans kept and verified
     * too. */
    for (int reuse = 0; reuse < 2; ++reuse)
    {
        session_native.reuse_plans = session_native.verify_pages = reuse != 0;
        CHECK(open_session(called, library, &memory, &a, false) == LITRYN_OK);
        for (int step = 0; step < 2; ++step)
        {
            CHECK(facts_of(a, &x));
            litryn_vector_destroy(&x);
            CHECK(pdf_of(a, &x));
            litryn_vector_destroy(&x);
            const char *now = step ? library : edited;
            CHECK(litryn_editor_session_library_supply(a, "lib/house.litryn", now, strlen(now)) ==
                  LITRYN_OK);
            for (int cold = 0; cold < 2; ++cold)
            {
                const char *doc = cold ? (step ? written : edited_written) : called;
                CHECK(open_session(doc, now, &other, &b, false) == LITRYN_OK);
                CHECK(facts_of(a, &x));
                CHECK(facts_of(b, &y));
                CHECK(same_bytes(&x, &y));
                litryn_vector_destroy(&x);
                litryn_vector_destroy(&y);
                CHECK(pdf_of(a, &x));
                CHECK(pdf_of(b, &y));
                CHECK(same_bytes(&x, &y));
                litryn_vector_destroy(&x);
                litryn_vector_destroy(&y);
                litryn_editor_session_destroy(b);
            }
        }
        litryn_editor_session_destroy(a);
    }
    session_native.reuse_plans = true;
    session_native.verify_pages = false;
    /* Refused at the style's name: an inset by side on a frame and `fill` overprint on a
     * line; a library's columns past 16 refuse the library. */
    static const char refusing[] = "\\let(pad: 4pt)\n\\style(sided, inset: (top: pad, left: 2pt))\n"
                                   "\\style(over, overprint: fill)\n";

    static const struct
    {
        const char *page;
        litryn_publishing_outcome outcome;
        litryn_publishing_hint hint;
    } refusals[] = {
        {"\\story(s, through: [f]){Words.}\n\\page(p, width: 3in, height: 3in){\\frame(f, width: "
         "1in, height: 1in, style: house.sided)}\n",
         LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_VALUE_KIND},
        {"\\page(p, width: 3in, height: 3in){\\line(to: (x: 1in, y: 1in), stroke: (r: 0, g: 0, "
         "b: 0), style: house.over)}\n",
         LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_OVERPRINT},
    };

    for (size_t i = 0; i < sizeof(refusals) / sizeof(*refusals); ++i)
    {
        char doc[512];
        snprintf(doc, sizeof(doc), "\\use(house, file: \"lib/house.litryn\")\n%s",
                 refusals[i].page);
        litryn_publishing_report graph = {0};
        CHECK(lua_option_graph(doc, refusing, false, &memory, &a, &graph));
        const char *at = strstr(doc, "house.");
        if (graph.outcome != refusals[i].outcome || graph.hint != refusals[i].hint ||
            graph.origin.start != (size_t)(strstr(at + 6, "house.") - doc) ||
            graph.origin.length != strlen("house.") + (i == 0 ? 5 : 4))
        {
            fprintf(stderr, "object property refusal %zu: outcome %d hint %d at %zu+%zu\n", i,
                    (int)graph.outcome, (int)graph.hint, graph.origin.start, graph.origin.length);
            return false;
        }
        litryn_publishing_report_destroy(&graph);
        litryn_editor_session_destroy(a);
    }
    {
        static const char columns[] = "\\style(wide, columns: 4294967295)\n";
        litryn_publishing_report graph = {0};
        CHECK(lua_option_graph("\\use(house, file: \"lib/house.litryn\")\n", columns, false,
                               &memory, &a, &graph));
        CHECK(graph.outcome == LITRYN_PUBLISHING_DEPENDENCY &&
              graph.dependency.kind == LITRYN_PUBLISHING_DEPENDENCY_LIBRARY);
        litryn_publishing_report_destroy(&graph);
        litryn_editor_session_destroy(a);
    }

    /* A library's style applying nothing on its element is refused at its name (3280): a
     * rectangle and a block take none of a group's opacity, blend and effects; a frame's columns
     * and a shape's overprint are read. A library's properties are never warned of by a
     * document's uses. */
    static const struct
    {
        const char *page;
        bool refused;
    } uses[] = {
        {"\\page(p, width: 3in, height: 3in){\\rectangle(width: 1in, height: 1in, fill: (r: 0, g: "
         "0, b: 0), style: house.look)}\n",
         true},
        {"\\page(p, width: 3in, height: 3in){\\rectangle(width: 1in, height: 1in, fill: (r: 0, g: "
         "0, b: 0), style: house.over)}\n",
         false},
        {"\\story(s, through: [f]){Words.}\n\\page(p, width: 3in, height: 3in){\\frame(f, width: "
         "2in, height: 1in, style: house.cols)}\n",
         false},
        {"\\paginate(t, size: a6){\\block(house.look){Words.}}\n", true},
    };

    for (size_t i = 0; i < sizeof(uses) / sizeof(*uses); ++i)
    {
        char doc[512];
        snprintf(doc, sizeof(doc), "\\use(house, file: \"lib/house.litryn\")\n%s", uses[i].page);
        litryn_publishing_report graph = {0};
        CHECK(lua_option_graph(doc, library, false, &memory, &a, &graph));
        if (uses[i].refused)
        {
            CHECK(graph.outcome == LITRYN_PUBLISHING_UNSUPPORTED &&
                  graph.hint == LITRYN_PUBLISHING_HINT_STYLE_APPLIES_NOTHING &&
                  graph.origin.start == (size_t)(strstr(doc, "house.look") - doc));
        }
        else
        {
            litryn_publishing_view v;
            CHECK(graph.outcome == LITRYN_PUBLISHING_READY &&
                  litryn_publishing_get(graph.result, &v) == LITRYN_OK);
            for (size_t k = 0; k < v.warning_count; ++k)
            {
                CHECK(v.warnings[k].kind != LITRYN_PUBLISHING_WARNING_STYLE_PROPERTY);
            }
        }
        litryn_publishing_report_destroy(&graph);
        litryn_editor_session_destroy(a);
    }
    CHECK(!memory.live_count && !memory.metadata_error && !other.live_count &&
          !other.metadata_error);
    puts("PASS a library style's columns, gutter, inset, overprint, opacity, blend, effects and "
         "wraps read the library's names, as written out; a library edit equals cold");
    return true;
}

/* An artwork input's default naming a library's colour, length or gradient, `inputs: (tint:
 * house.rust)`, or a record's field, the library's `house.kit.ink` or the document's `kit.ink`
 * (LANGUAGE §3, `inputs:`): each draws as the colour written out at the use;
 * a library edit equals cold. */
static bool library_input_default(void)
{
    static const char library[] = "\\let(rust: (r: 180, g: 80, b: 40), kit: (ink: (r: 20, g: 90, "
                                  "b: 160)), gap: 4mm, tide: \\linear-gradient([rust, kit.ink]))\n";
    static const char edited[] = "\\let(rust: (r: 120, g: 60, b: 30), kit: (ink: (r: 20, g: 90, "
                                 "b: 160)), gap: 6mm, tide: \\linear-gradient([rust, kit.ink]))\n";
#define INPUT_DEFAULT_DOC(A, B, C, D, USE_A, USE_B, USE_C, USE_D) \
    "\\use(house, file: \"lib/house.litryn\")\n" \
    "\\let(kit: (ink: (r: 10, g: 140, b: 60)))\n" \
    "\\artwork(a, inputs: (tint: " A ")){\\ellipse(width: 4mm, height: 4mm, fill: tint)}\n" \
    "\\artwork(b, inputs: (tint: " B ")){\\rectangle(width: 4mm, height: 4mm, fill: tint)}\n" \
    "\\artwork(c, inputs: (tint: " C ")){\\ellipse(width: 6mm, height: 3mm, fill: tint)}\n" \
    "\\artwork(d, inputs: (" D ")){\\rectangle(width: w, height: 3mm, fill: tone)}\n" \
    "\\page(p, width: 5in, height: 4in){\\a(x: 1in, y: 1in" USE_A ")\\b(x: 2in, y: 1in" USE_B \
    ")\\c(x: 3in, y: 1in" USE_C ")\\d(x: 1in, y: 2in" USE_D ")}\n"
    static const char called[] = INPUT_DEFAULT_DOC(
        "house.rust", "house.kit.ink", "kit.ink", "w: house.gap, tone: house.tide", "", "", "", "");
    static const char written[] =
        INPUT_DEFAULT_DOC("color", "color", "color", "w: 4mm, tone: paint", ", tint: house.rust",
                          ", tint: house.kit.ink", ", tint: kit.ink", ", tone: house.tide");
    /* Opened with the edited library: its gradient reads the edited colour. */
    static const char edited_written[] = INPUT_DEFAULT_DOC(
        "color", "color", "color", "w: 6mm, tone: paint", ", tint: (r: 120, g: 60, b: 30)",
        ", tint: (r: 20, g: 90, b: 160)", ", tint: (r: 10, g: 140, b: 60)", ", tone: house.tide");
    static const char black[] = INPUT_DEFAULT_DOC("black", "house.kit.ink", "kit.ink",
                                                  "w: house.gap, tone: house.tide", "", "", "", "");
#undef INPUT_DEFAULT_DOC
    test_allocator_state memory = {0};
    litryn_editor_session *a = NULL, *b = NULL;
    litryn_vector x = {0}, y = {0};
    CHECK(open_session(called, library, &memory, &a, false) == LITRYN_OK);
    CHECK(open_session(written, library, &memory, &b, false) == LITRYN_OK);
    CHECK(facts_of(a, &x));
    CHECK(facts_of(b, &y));
    CHECK(same_bytes(&x, &y));
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(b);
    CHECK(open_session(black, library, &memory, &b, false) == LITRYN_OK);
    CHECK(facts_of(b, &y));
    CHECK(!same_bytes(&x, &y)); /* The default is read, not black. */
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(b);
    CHECK(litryn_editor_session_library_supply(a, "lib/house.litryn", edited, strlen(edited)) ==
          LITRYN_OK);
    CHECK(facts_of(a, &x));
    CHECK(open_session(called, edited, &memory, &b, false) == LITRYN_OK);
    CHECK(facts_of(b, &y));
    CHECK(same_bytes(&x, &y));
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(b);
    CHECK(open_session(edited_written, edited, &memory, &b, false) == LITRYN_OK);
    CHECK(facts_of(b, &y));
    CHECK(same_bytes(&x, &y)); /* The edit reads as the edited colour written out. */
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(b);
    litryn_editor_session_destroy(a);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS an artwork input's default names a library's colour, length or gradient or a "
         "record's field, drawn as the value written out; a library edit equals cold");
    return true;
}

/* A library's record's or line's field as a dash, `house.pen.dash`, `house.kit.dash` and a field
 * naming the library's list, `house.kit.name`: each reads as the list written out, and a library
 * edit to it equals cold. */
static bool library_field_dash(void)
{
    static const char library[] =
        "\\let(gap: 1.5pt, beat: [gap, 3pt], kit: (dash: [gap, 2pt], name: beat), "
        "pen: (paint: black, width: 1pt, dash: [2pt, 1pt]))\n";
    static const char edited[] =
        "\\let(gap: 2.5pt, beat: [gap, 3pt], kit: (dash: [gap, 2pt], name: beat), "
        "pen: (paint: black, width: 1pt, dash: [4pt, 1pt]))\n";
#define FIELD_DASH_DOC(A, B, C) \
    "\\use(house, file: \"lib/house.litryn\")\n" \
    "\\page(p, width: 5in, height: 4in){\\line(x: 1in, y: 0.5in, to: (x: 3in, y: 0.5in), " \
    "stroke: (paint: black, width: 1pt, dash: " A \
    "))\\line(x: 1in, y: 1in, to: (x: 3in, y: 1in), " \
    "stroke: (paint: black, width: 1pt, dash: " B "))}\n" \
    "\\paginate(s){\\table(row-rule: (width: 0.5pt, dash: " C ")){\\row{a | b}\\row{c | d}}}\n"
    static const char called[] =
        FIELD_DASH_DOC("house.pen.dash", "house.kit.dash", "house.kit.name");
    static const char written[] = FIELD_DASH_DOC("[2pt, 1pt]", "[1.5pt, 2pt]", "[1.5pt, 3pt]");
    static const char *const others[] = {
        FIELD_DASH_DOC("[4pt, 1pt]", "[2.5pt, 2pt]", "[2.5pt, 3pt]"),
        FIELD_DASH_DOC("[2pt, 1pt]", "[1.5pt, 3pt]", "[1.5pt, 3pt]")};
    test_allocator_state memory = {0};
    litryn_editor_session *a = NULL, *b = NULL;
    litryn_vector x = {0}, y = {0};
    CHECK(open_session(called, library, &memory, &a, false) == LITRYN_OK);
    CHECK(open_session(written, library, &memory, &b, false) == LITRYN_OK);
    CHECK(facts_of(a, &x));
    CHECK(facts_of(b, &y));
    CHECK(same_bytes(&x, &y));
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(b);
    CHECK(open_session(others[1], library, &memory, &b, false) == LITRYN_OK);
    CHECK(facts_of(b, &y));
    CHECK(!same_bytes(&x, &y)); /* The fields are read, not a neighbour's list. */
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(b);
    CHECK(litryn_editor_session_library_supply(a, "lib/house.litryn", edited, strlen(edited)) ==
          LITRYN_OK);
    CHECK(facts_of(a, &x));
    CHECK(open_session(called, edited, &memory, &b, false) == LITRYN_OK);
    CHECK(facts_of(b, &y));
    CHECK(same_bytes(&x, &y));
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(b);
    CHECK(open_session(others[0], library, &memory, &b, false) == LITRYN_OK);
    CHECK(facts_of(b, &y));
    CHECK(same_bytes(&x, &y)); /* The edit reads as the edited fields written out. */
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(b);
    litryn_editor_session_destroy(a);
    static const char *const unlisted[] = {"house.pen.width", "house.kit.nope", "house.nope.dash"};
    for (size_t i = 0; i < sizeof(unlisted) / sizeof(unlisted[0]); ++i)
    {
        char doc[512];
        snprintf(doc, sizeof(doc),
                 "\\use(house, file: \"lib/house.litryn\")\n"
                 "\\page(p, width: 5in, height: 4in){\\line(x: 1in, y: 0.5in, to: (x: 3in, y: "
                 "0.5in), stroke: (paint: black, width: 1pt, dash: %s))}\n",
                 unlisted[i]);
        CHECK(open_session(doc, library, &memory, &a, false) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(a, &report) == LITRYN_OK && report.status == LITRYN_OK);
        /* The dash stands in left out, the one problem at the name it reads. */
        const size_t at = (size_t)(strstr(doc, unlisted[i]) - doc);
        litryn_editor_problem problem;
        CHECK(litryn_editor_session_problems_from(a, 0, &problem, 1) == 1 &&
              problem.code < LITRYN_PUBLISHING_WARNING_BASE && problem.from <= at &&
              problem.to >= at + strlen(unlisted[i]));
        litryn_editor_session_destroy(a);
    }
#undef FIELD_DASH_DOC
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a library's record's or line's field is a dash, as written out, a field naming the "
         "library's list too; a library edit equals cold; a field holding no list stands in, "
         "left out");
    return true;
}

/* The graph a session builds for `doc` over `library`, trusted or not. */
static bool lua_option_graph(const char *doc, const char *library, bool trust,
                             test_allocator_state *memory, litryn_editor_session **s,
                             litryn_publishing_report *graph)
{
    CHECK(open_session(doc, library, memory, s, trust) == LITRYN_OK);
    CHECK(litryn_editor_session_publishing(*s, litryn_editor_session_state(*s).revision, graph) ==
          LITRYN_OK);
    graph_first_problem(graph);
    return true;
}

/* Lua-valued calls in options run in their declaring file (LANGUAGE §9): a library's command
 * with its own helpers, a number as its nearest nine-digit decimal, a whole number, and a result
 * of another kind or a failure refused at the call; untrusted, nothing runs and the call stands in.
 */
static bool lua_values_in_options(void)
{
#define FRAME(x) \
    "\\story(s, through: [f]){Text.}\n" \
    "\\page(p, size: a6){\\frame(f, x: " x ", y: 10mm, width: 40mm, height: 40mm)}\n"
    static const char lib[] = "\\lua{ function step(n) return n * 9 / 2 end }\n"
                              "\\command(gutter, inputs: (n: 1), subject: n, returns: length){ "
                              "step(n) * mm }\n";
    static const char used[] =
        "\\use(house, file: \"lib/house.litryn\")\n" FRAME("\\house.gutter(2)");

    const struct
    {
        const char *doc;
        bool trust;
        litryn_publishing_hint hint; /* NONE: ready, x as below. */
        litryn_u64 numerator, denominator;
    } cases[] = {
        {used, true, LITRYN_PUBLISHING_HINT_NONE, 45, 127}, /* 9mm */
        /* Untrusted: nothing runs, the call stands in as an inch and warns (4010). */
        {used, false, LITRYN_PUBLISHING_HINT_NONE, 1, 1},
        {"\\command(third, returns: number){ 1 / 3 }\n" FRAME("\\third * 1in"), true,
         LITRYN_PUBLISHING_HINT_NONE, 333333333, 1000000000},
        {"\\command(two, returns: integer){ 2 }\n" FRAME("\\two * 1in"), true,
         LITRYN_PUBLISHING_HINT_NONE, 2, 1},
        {"\\command(half, returns: integer){ 2.5 }\n" FRAME("\\half * 1in"), true,
         LITRYN_PUBLISHING_HINT_COMMAND_KIND, 0, 0},
        {"\\command(bare, returns: length){ 3 }\n" FRAME("\\bare"), true,
         LITRYN_PUBLISHING_HINT_COMMAND_KIND, 0, 0},
        {"\\command(broken, returns: length){ error('no') }\n" FRAME("\\broken"), true,
         LITRYN_PUBLISHING_HINT_LUA_FAILED, 0, 0},
    };

#undef FRAME
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_publishing_report graph = {0};
        CHECK(lua_option_graph(cases[i].doc, lib, cases[i].trust, &memory, &s, &graph));
        litryn_publishing_view view;
        const bool ready = graph.outcome == LITRYN_PUBLISHING_READY &&
                           litryn_publishing_get(graph.result, &view) == LITRYN_OK;
        if (cases[i].hint == LITRYN_PUBLISHING_HINT_NONE
                ? !ready ||
                      litryn_publishing_frame_at(view.order, 0)
                              .definition->lengths[LITRYN_PUBLISHING_X]
                              .absolute.numerator != cases[i].numerator ||
                      litryn_publishing_frame_at(view.order, 0)
                              .definition->lengths[LITRYN_PUBLISHING_X]
                              .absolute.denominator != cases[i].denominator
                : graph.outcome != LITRYN_PUBLISHING_UNSUPPORTED || graph.hint != cases[i].hint)
        {
            fprintf(stderr, "Lua option case %zu: outcome %d hint %d\n", i, (int)graph.outcome,
                    (int)graph.hint);
            return false;
        }
        /* Exactly the untrusted case warns, at the call. */
        CHECK(!ready ||
              (view.warning_count == 1 &&
               view.warnings[0].kind == LITRYN_PUBLISHING_WARNING_NEEDS_TRUST) == !cases[i].trust);
        litryn_publishing_report_destroy(&graph);
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    puts("PASS Lua-valued options: a library's command and helpers, numbers, whole numbers, kinds "
         "and failures at the call, nothing run untrusted");
    return true;
}

/* A library's `returns: visual` command (LANGUAGE §9) is drawn where the document calls it, in
 * a page, in its own artwork or in text, as the visual written there is, its colour the library's;
 * a library edit of it equals a cold session. */
static bool library_visuals_are_drawn(void)
{
    static const char library[] =
        "\\command(bar, inputs: (w: length), returns: visual){ return doc.rectangle{width = w, "
        "height = 6 * mm, fill = 'house-ink'} }\n"
        "\\let(house-ink: (r: 200, g: 0, b: 0))\n";
    static const char wider[] =
        "\\command(bar, inputs: (w: length), returns: visual){ return doc.rectangle{width = w + 1 "
        "* mm, height = 6 * mm, fill = 'house-ink'} }\n"
        "\\let(house-ink: (r: 200, g: 0, b: 0))\n";
    static const char written_library[] = "\\let(house-ink: (r: 200, g: 0, b: 0))\n";
    static const char called[] = "\\use(house, file: \"lib/house.litryn\")\n"
                                 "\\let(house-ink: (r: 0, g: 0, b: 200))\n"
                                 "\\artwork(chart){\\house.bar(w: 9mm)}\n"
                                 "\\story(s, through: [f]){Words \\house.bar(w: 4mm) end.}\n"
                                 "\\page(p, size: a5){\n"
                                 "  \\frame(f, x: 3in, y: 1in, width: 1in, height: 1in)\n"
                                 "  \\group(x: 1in, y: 1in){\\house.bar(w: 12mm)}\n"
                                 "  \\chart(x: 1in, y: 3in)\n"
                                 "}\n";
    static const char written[] = "\\use(house, file: \"lib/house.litryn\")\n"
                                  "\\let(house-ink: (r: 0, g: 0, b: 200))\n"
                                  "\\artwork(chart){\\group{\\rectangle(fill: house.house-ink, "
                                  "height: 6mm, width: 9mm)}}\n"
                                  "\\artwork(mark){\\group{\\rectangle(fill: house.house-ink, "
                                  "height: 6mm, width: 4mm)}}\n"
                                  "\\story(s, through: [f]){Words \\mark end.}\n"
                                  "\\page(p, size: a5){\n"
                                  "  \\frame(f, x: 3in, y: 1in, width: 1in, height: 1in)\n"
                                  "  \\group(x: 1in, y: 1in){\\group{\\rectangle(fill: "
                                  "house.house-ink, height: 6mm, width: 12mm)}}\n"
                                  "  \\chart(x: 1in, y: 3in)\n"
                                  "}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *a = NULL, *b = NULL, *cold = NULL;
    litryn_vector x = {0}, y = {0};
    CHECK(open_session(called, library, &memory, &a, true) == LITRYN_OK);
    CHECK(open_session(written, written_library, &memory, &b, true) == LITRYN_OK);
    CHECK(facts_of(a, &x));
    CHECK(facts_of(b, &y));
    if (!same_bytes(&x, &y))
        fprintf(stderr, "called:\n%.*s\nwritten:\n%.*s\n", (int)x.length, (const char *)x.data,
                (int)y.length, (const char *)y.data);
    CHECK(same_bytes(&x, &y));
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    /* Its Lua changed, the grant lapses (as any library's Lua's does) and is given again. */
    CHECK(litryn_editor_session_library_supply(a, "lib/house.litryn", wider, strlen(wider)) ==
          LITRYN_OK);
    litryn_editor_command trust = {.sequence = 2,
                                   .revision = litryn_editor_session_state(a).revision,
                                   .kind = LITRYN_EDITOR_TRUST};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(a, &trust, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(facts_of(a, &x));
    CHECK(open_session(called, wider, &memory, &cold, true) == LITRYN_OK);
    CHECK(facts_of(cold, &y));
    CHECK(same_bytes(&x, &y));
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(cold);
    litryn_editor_session_destroy(b);
    litryn_editor_session_destroy(a);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a library's visual command is drawn in a page, in an artwork and in text; "
         "a library edit equals cold");
    return true;
}

/* doc.place in a library's Lua names the document's artwork when the library declares none by that
 * name: a library's figure of the document's chart composes as the figure written in the
 * document. */
static bool library_figure_places_the_documents_artwork(void)
{
    static const char library[] = "\\command(fig, returns: blocks){ return doc.figure{body = "
                                  "doc.place{'chart'}} }\n";
    static const char called[] =
        "\\use(house, file: \"lib/house.litryn\")\n"
        "\\artwork(chart){\\rectangle(width: 9mm, height: 6mm, fill: (r: 0, g: 0, b: 200))}\n"
        "\\paginate(s){Before.\n\n\\house.fig\n\nAfter.}\n";
    static const char written[] =
        "\\use(house, file: \"lib/house.litryn\")\n"
        "\\artwork(chart){\\rectangle(width: 9mm, height: 6mm, fill: (r: 0, g: 0, b: 200))}\n"
        "\\paginate(s){Before.\n\n\\figure{\\chart}\n\nAfter.}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *a = NULL, *b = NULL;
    litryn_vector x = {0}, y = {0};
    CHECK(open_session(called, library, &memory, &a, true) == LITRYN_OK);
    CHECK(open_session(written, library, &memory, &b, true) == LITRYN_OK);
    CHECK(facts_of(a, &x));
    CHECK(facts_of(b, &y));
    if (!same_bytes(&x, &y))
        fprintf(stderr, "called:\n%.*s\nwritten:\n%.*s\n", (int)x.length, (const char *)x.data,
                (int)y.length, (const char *)y.data);
    CHECK(same_bytes(&x, &y));
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(b);
    litryn_editor_session_destroy(a);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a library's doc.place names the document's artwork");
    return true;
}

/* Edit stops in the session's publication. */
static size_t edit_stops(litryn_editor_session *s)
{
    litryn_live_report report;
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    if (litryn_editor_session_prepare(s, &report) != LITRYN_OK || report.status != LITRYN_OK ||
        litryn_editor_session_snapshot(s, &snap) != LITRYN_OK || !snap.interaction ||
        litryn_native_edit_get(snap.interaction, &geometry) != LITRYN_OK)
    {
        return SIZE_MAX;
    }
    return geometry.count;
}

#define ARTWORKS(p) \
    "\\let(" p "rust: (r: 160, g: 70, b: 40), " p "edition: \"Autumn\")\n" \
    "\\style(" p "lead, font-weight: 700, color: " p "rust)\n" \
    "\\artwork(" p "dot, inputs: (tone: " p "rust)){\\ellipse(width: 4mm, height: 4mm, fill: " \
    "tone)}\n" \
    "\\artwork(" p "header, inputs: (headline: \"Report\", tone: " p "rust, depth: 1in)){\n" \
    "  \\rectangle(width: 4in, height: depth, fill: tone)\n" \
    "  \\" p "dot(x: 0.1in, y: 0.1in)\n" \
    "  \\frame(x: 0.2in, y: 0.2in, width: 3.5in, height: 0.6in){\\format(" p \
    "lead){\\headline} \\color(" p "rust){\\" p "edition}: \\body}\n" \
    "}\n"
/* The document's own names, which the library's artworks never read. */
#define ARTWORK_DOC \
    "\\use(house, file: \"lib/house.litryn\")\n" \
    "\\let(rust: (r: 0, g: 0, b: 200), sand: (r: 220, g: 200, b: 160))\n" \
    "\\style(lead, italic: true)\n" \
    "\\artwork(dot){\\rectangle(width: 1in, height: 1in, fill: black)}\n"
#define ARTWORK_PAGE(p) \
    "\\page(p, width: 6in, height: 4in){\n" \
    "  \\" p "header(x: 0.5in, y: 0.5in, headline: \"Results\", tone: sand){Body text.}\n" \
    "  \\" p "dot(x: 5in, y: 3in)\n" \
    "}\n"

/* A library's artworks (LANGUAGE "Project-local libraries"): `\house.header` composes as the
 * same artworks written in the document under other names, its body, nested use, style, colour
 * and shown value read in the library's names and its inputs in the document's, though the
 * document declares a `rust`, a `lead` and a `dot` of its own. Their frames' text takes no caret,
 * as an artwork's frame text never does: it is edited in the library's source. A library edit and a
 * document edit each equal cold, with plans kept and verified too. */
static bool library_artworks_compose_as_written(void)
{
    static const char library[] = ARTWORKS("");
    static const char edited[] =
        "\\let(rust: (r: 20, g: 80, b: 140), edition: \"Winter\")\n"
        "\\style(lead, font-weight: 700, color: rust)\n"
        "\\artwork(dot, inputs: (tone: rust)){\\ellipse(width: 6mm, height: 4mm, fill: tone)}\n"
        "\\artwork(header, inputs: (headline: \"Report\", tone: rust, depth: 1in)){\n"
        "  \\rectangle(width: 4in, height: depth, fill: tone)\n"
        "  \\dot(x: 0.1in, y: 0.1in)\n"
        "  \\frame(x: 0.2in, y: 0.2in, width: 3.5in, height: 0.6in){\\format(lead){\\headline} "
        "\\color(rust){\\edition}: \\body}\n"
        "}\n";
    static const char called[] = ARTWORK_DOC ARTWORK_PAGE("house.");
    static const char written[] = ARTWORK_DOC ARTWORKS("l") ARTWORK_PAGE("l");
    test_allocator_state memory = {0}, other = {0};
    litryn_editor_session *a = NULL, *b = NULL;
    litryn_vector x = {0}, y = {0};
    CHECK(open_session(called, library, &memory, &a, false) == LITRYN_OK);
    CHECK(open_session(written, library, &other, &b, false) == LITRYN_OK);
    CHECK(pdf_of(a, &x));
    CHECK(pdf_of(b, &y));
    CHECK(same_bytes(&x, &y));
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    CHECK(edit_stops(a) == 0 && edit_stops(b) == 0);
    litryn_editor_session_destroy(b);
    litryn_editor_session_destroy(a);
    for (int reuse = 0; reuse < 2; ++reuse)
    {
        session_native.reuse_plans = session_native.verify_pages = reuse != 0;
        CHECK(open_session(called, library, &memory, &a, false) == LITRYN_OK);
        CHECK(facts_of(a, &x));
        litryn_vector_destroy(&x);
        CHECK(litryn_editor_session_library_supply(a, "lib/house.litryn", edited, strlen(edited)) ==
              LITRYN_OK);
        CHECK(open_session(called, edited, &other, &b, false) == LITRYN_OK);
        CHECK(facts_of(a, &x));
        CHECK(facts_of(b, &y));
        CHECK(same_bytes(&x, &y));
        litryn_vector_destroy(&x);
        litryn_vector_destroy(&y);
        CHECK(pdf_of(a, &x));
        CHECK(pdf_of(b, &y));
        CHECK(same_bytes(&x, &y));
        litryn_vector_destroy(&x);
        litryn_vector_destroy(&y);
        litryn_editor_session_destroy(b);
        /* A document edit: the use's headline. */
        const size_t at = (size_t)(strstr(called, "Results") - called);
        const litryn_editor_source_change change = {at, at + 7, "Findings", 8};
        litryn_editor_command source = {.sequence = 3,
                                        .revision = litryn_editor_session_state(a).revision,
                                        .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                        .changes = &change,
                                        .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(a, &source, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        char changed[sizeof(called) + 1];
        CHECK(snprintf(changed, sizeof(changed), "%.*sFindings%s", (int)at, called,
                       called + at + 7) < (int)sizeof(changed));
        CHECK(open_session(changed, edited, &other, &b, false) == LITRYN_OK);
        CHECK(facts_of(a, &x));
        CHECK(facts_of(b, &y));
        CHECK(same_bytes(&x, &y));
        litryn_vector_destroy(&x);
        litryn_vector_destroy(&y);
        CHECK(pdf_of(a, &x));
        CHECK(pdf_of(b, &y));
        CHECK(same_bytes(&x, &y));
        litryn_vector_destroy(&x);
        litryn_vector_destroy(&y);
        litryn_editor_session_destroy(b);
        litryn_editor_session_destroy(a);
    }
    session_native.reuse_plans = true;
    session_native.verify_pages = false;
    CHECK(!memory.live_count && !memory.metadata_error);
    CHECK(!other.live_count && !other.metadata_error);
    puts("PASS a library's artworks compose as written, read in its names, warm equal to cold");
    return true;
}

/* A library's artwork calls the library's commands, `\note` there being `\house.note`, and its
 * Lua's doc.place names the library's own artwork: each as written in the document under other
 * names, though the document declares a `note` and a `dot` of its own. */
static bool library_artworks_call_the_librarys_commands(void)
{
#define CALLS(p) \
    "\\let(" p "rust: (r: 160, g: 70, b: 40))\n" \
    "\\style(" p "aside, italic: true)\n" \
    "\\command(" p "note, inputs: (kind: \"Note\"), takes: inline){\n" \
    "  return doc.format({style= '" p "aside', body = doc.content({doc.text(kind .. ': '), " \
    "doc.forward(body)})})\n" \
    "}\n" \
    "\\artwork(" p "dot, inputs: (tone: " p "rust)){\\ellipse(width: 4mm, height: 4mm, fill: " \
    "tone)}\n" \
    "\\command(" p "stamp, returns: visual){ return doc.place{'" p \
    "dot', x = 1 * inch, y = 1 * inch} }\n" \
    "\\artwork(" p "head){\n" \
    "  \\" p "stamp\n" \
    "  \\frame(x: 0.5in, y: 0.6in, width: 4in, height: 0.5in){\\" p \
    "note(kind: \"Kit\"){\\body}}\n" \
    "}\n"
#define CALLS_DOC \
    "\\use(house, file: \"lib/house.litryn\")\n" \
    "\\command(note, takes: inline){ return doc.text('the document') }\n" \
    "\\artwork(dot){\\rectangle(width: 1in, height: 1in, fill: black)}\n"
    static const char library[] = CALLS("");
    static const char called[] =
        CALLS_DOC "\\page(p, width: 6in, height: 4in){\\house.head{Results}}\n";
    static const char written[] =
        CALLS_DOC CALLS("l") "\\page(p, width: 6in, height: 4in){\\lhead{Results}}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *a = NULL, *b = NULL;
    litryn_vector x = {0}, y = {0};
    CHECK(open_session(called, library, &memory, &a, true) == LITRYN_OK);
    CHECK(open_session(written, library, &memory, &b, true) == LITRYN_OK);
    CHECK(pdf_of(a, &x));
    CHECK(pdf_of(b, &y));
    CHECK(same_bytes(&x, &y));
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(b);
    litryn_editor_session_destroy(a);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a library's artwork calls the library's commands and places its own artworks");
    return true;
#undef CALLS
#undef CALLS_DOC
}

static bool has_tag(const litryn_vector *tags, const char *tag)
{
    for (size_t at = 0; at < tags->length; at += strlen((const char *)tags->data + at) + 1)
    {
        if (!strcmp((const char *)tags->data + at, tag))
        {
            return true;
        }
    }
    return false;
}

/* The languages a document and the libraries it uses declare, before any composition: each literal
 * `language:` once, normalized, wherever below its option the value stands, a word the tag it
 * spells (`other`, whatever a `\\let` of that name holds). A composition after it begins with the
 * graph that says them. Every allocation failure leaves no tags and nothing allocated. */
static bool declared_languages_are_read(void)
{
    static const char library[] = "\\style(nordic, language: nb)\n";
    static const char unused[] = "\\style(roman, language: la)\n";
    static const char source[] =
        "\\use(house, file: \"lib/house.litryn\")\n"
        "\\let(other, \"fr\")\n"
        "\\style(basic, language: \"da\", hyphenate: true)\n"
        "\\style(quote, language: de)\n"
        "\\paginate(s){Tekst \\format(language: \"EN-GB\"){words} \\format(language: de){mehr}\n"
        "\n"
        "\\block(language:\n"
        "  \n"
        "  \n"
        "  \"sv\"){Text} \\format(language: other){texte}}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(open_session(source, library, &memory, &s, false) == LITRYN_OK &&
          litryn_editor_session_library_supply(s, "lib/unused.litryn", unused,
                                               sizeof(unused) - 1) == LITRYN_OK);
    litryn_vector tags;
    CHECK(litryn_vector_init(&tags, test_allocator_make(&memory), 1, 1) == LITRYN_OK);
    CHECK(litryn_editor_session_languages(s, &tags) == LITRYN_OK);
    static const char *const expected[] = {"da", "de", "en-gb", "sv", "other", "nb"};
    size_t found = 0;
    for (size_t at = 0; at < tags.length; at += strlen((const char *)tags.data + at) + 1)
    {
        ++found;
    }
    for (size_t k = 0; k < sizeof(expected) / sizeof(*expected); ++k)
    {
        CHECK(has_tag(&tags, expected[k]));
    }
    CHECK(found == sizeof(expected) / sizeof(*expected));
    /* Of the same revision nothing is read again, before its composition, which makes no graph of
     * its own, and after it. */
    litryn_vector again;
    CHECK(litryn_vector_init(&again, test_allocator_make(&memory), 1, 1) == LITRYN_OK &&
          litryn_vector_reserve(&again, tags.length) == LITRYN_OK);
    for (size_t composed = 0; composed < 2; ++composed)
    {
        const size_t before = memory.attempts;
        CHECK(litryn_editor_session_languages(s, &again) == LITRYN_OK);
        CHECK(memory.attempts == before && again.length == tags.length &&
              !memcmp(again.data, tags.data, tags.length));
        litryn_live_report report;
        CHECK(composed || (litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                           report.status == LITRYN_OK && !report.text_items_made));
    }
    /* An edit of a value is read again, as a cold reading of the edited source. */
    const size_t at = (size_t)(strstr(source, "\"sv\"") - source) + 1;
    const litryn_editor_source_change change = {at, at + 2, "fi", 2};
    litryn_editor_command edit = {.sequence = 1,
                                  .revision = litryn_editor_session_state(s).revision,
                                  .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                  .changes = &change,
                                  .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &edit, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_languages(s, &again) == LITRYN_OK);
    CHECK(again.length == tags.length && has_tag(&again, "fi") && !has_tag(&again, "sv"));
    /* A tag of any length is read whole: 438 bytes, past the line it starts on. */
#define EIGHT "abcdefgh-abcdefgh-abcdefgh-abcdefgh-abcdefgh-abcdefgh-abcdefgh-abcdefgh-"
    static const char tag[] = "fi-x-" EIGHT EIGHT EIGHT EIGHT EIGHT EIGHT "z";
#undef EIGHT
    const litryn_editor_source_change longer = {at, at + 2, tag, sizeof(tag) - 1};
    edit.sequence = 2;
    edit.revision = litryn_editor_session_state(s).revision;
    edit.changes = &longer;
    CHECK(litryn_editor_session_execute(s, &edit, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_languages(s, &again) == LITRYN_OK);
    CHECK(has_tag(&again, tag) && !has_tag(&again, "fi") &&
          again.length == tags.length - 3 + sizeof(tag));
    litryn_vector_destroy(&again);
    /* A failure anywhere in a first reading leaves no tags, and the next reading is whole. */
    for (size_t attempt = 1;; ++attempt)
    {
        litryn_editor_session *fresh = NULL;
        CHECK(open_session(source, library, &memory, &fresh, false) == LITRYN_OK);
        litryn_vector failing;
        CHECK(litryn_vector_init(&failing, test_allocator_make(&memory), 1, 1) == LITRYN_OK);
        memory.attempts = 0;
        memory.fail_on_attempt = attempt;
        const litryn_result r = litryn_editor_session_languages(fresh, &failing);
        memory.fail_on_attempt = 0;
        CHECK(r == LITRYN_OK || (r == LITRYN_ERROR_OUT_OF_MEMORY && !failing.length));
        if (r != LITRYN_OK)
        {
            CHECK(litryn_editor_session_languages(fresh, &failing) == LITRYN_OK);
        }
        CHECK(failing.length == tags.length && !memcmp(failing.data, tags.data, tags.length));
        litryn_vector_destroy(&failing);
        litryn_editor_session_destroy(fresh);
        if (r == LITRYN_OK)
        {
            break;
        }
    }
    litryn_vector_destroy(&tags);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

int main(void)
{
    static test_allocator_state fonts;
    CHECK(session_fonts(&fonts));
    /* As the editor's sessions: what is edited takes what its last publication holds. */
    session_native.reuse_plans = session_native.update_sections = session_native.glyph_runs = true;
    session_native.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    session_native.retention_allocator = litryn_allocator_system();
    return composes_and_generated_text_appears() && commands_refuse_precisely() &&
                   isolation_is_per_owner() && helper_refusals_name_the_mistake() &&
                   library_arguments_read_document_values() && misplaced_lua_in_text_is_located() &&
                   library_edit_recomposes_dependents() && library_values_warm_equal_cold() &&
                   library_calls_follow_its_file() && library_outlines_warm_equal_cold() &&
                   geometry_input_names_a_library_outline() &&
                   library_list_reaches_a_document_call() && trust_covers_used_libraries() &&
                   library_lua_generates_maths() && colour_inputs_keep_the_callers_names() &&
                   lua_values_in_options() && library_visuals_are_drawn() &&
                   library_figure_places_the_documents_artwork() &&
                   library_list_in_dash_and_widths() && library_field_dash() &&
                   library_input_default() && library_box_styles() && library_object_styles() &&
                   library_object_properties() && library_artworks_compose_as_written() &&
                   library_artworks_call_the_librarys_commands() && declared_languages_are_read()
               ? 0
               : 1;
}
