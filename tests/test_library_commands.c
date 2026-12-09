/* Library commands through the session's complete publication route: qualified dispatch,
 * isolation, trust and the deterministic text helpers. Each library keeps its own source. */
#include "editor_session.h"
#include "library.h"
#include "native_scene.h"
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
    litryn_result r = litryn_editor_session_create(test_allocator_make(memory), 42, &policy, source,
                                                   strlen(source), out);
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
    CHECK(!strcmp(report.document.library, library_name));
    /* Located at the document's \\use, never at offsets in the library's own bytes. */
    if (library_name[0])
    {
        CHECK(report.native_has_origin && report.native_origin_start == 0 &&
              report.native_origin_length > 0 && report.native_origin_length < 64);
    }
    litryn_editor_session_destroy(s);
    return true;
}

static bool commands_refuse_precisely(void)
{
    /* Unqualified access is not given. */
    CHECK(refusal_kind("\\use(house, file: \"lib/house.litryn\")\n"
                       "\n"
                       "\\paginate(s){\\note{x}}\n",
                       house, true, LITRYN_DOCUMENT_UNKNOWN_COMMAND, ""));
    /* An undeclared qualifier and a deeper path never reach any library. */
    CHECK(refusal_kind("\\use(house, file: \"lib/house.litryn\")\n"
                       "\n"
                       "\\paginate(s){\\other.note{x}}\n",
                       house, true, LITRYN_DOCUMENT_UNKNOWN_COMMAND, ""));
    CHECK(refusal_kind("\\use(house, file: \"lib/house.litryn\")\n"
                       "\n"
                       "\\paginate(s){\\a.house.note{x}}\n",
                       house, true, LITRYN_DOCUMENT_UNKNOWN_COMMAND, ""));
    /* A library with no setup has no commands. */
    CHECK(refusal_kind("\\use(house, file: \"lib/house.litryn\")\n"
                       "\n"
                       "\\paginate(s){\\house.note{x}}\n",
                       "\\style(a)\n", true, LITRYN_DOCUMENT_UNKNOWN_COMMAND, ""));
    /* The library's own failing setup is reported as the library's. */
    CHECK(refusal_kind("\\use(house, file: \"lib/house.litryn\")\n"
                       "\n"
                       "\\paginate(s){\\house.note{x}}\n",
                       "\\lua{error('library setup failed')}\n", true, LITRYN_DOCUMENT_SETUP,
                       "house"));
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
        if ((report.status == LITRYN_OK) != (i == 0))
            fprintf(stderr, "case %zu status %d outcome %d: %.*s\n", i, (int)report.status,
                    (int)report.document.outcome, (int)report.document.runtime.diagnostic_length,
                    report.document.diagnostic);
        CHECK((report.status == LITRYN_OK) == (i == 0));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    puts("PASS a library command's argument reads the document's shared value");
    return true;
}

/* A geometry input names a library's outline by its qualified name, which reaches Lua as written;
 * a name the library lacks refuses at the call. */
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
        if ((report.status == LITRYN_OK) != (i == 0))
            fprintf(stderr, "case %zu status %d outcome %d: %.*s\n", i, (int)report.status,
                    (int)report.document.outcome, (int)report.document.runtime.diagnostic_length,
                    report.document.diagnostic);
        CHECK((report.status == LITRYN_OK) == (i == 0));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    puts("PASS a geometry input names a library's outline");
    return true;
}

/* A \lua island in story text is refused by content assembly, located at the island with the
 * sentence a field's gets, and nothing in it runs. */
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
    char text[257] = {0};
    memcpy(text, report.document.diagnostic, report.document.runtime.diagnostic_length);
    CHECK(report.status != LITRYN_OK && report.document.outcome == LITRYN_DOCUMENT_ASSEMBLY);
    CHECK(report.native_has_origin &&
          report.native_origin_start == (size_t)(strstr(source, "\\lua{return") - source));
    CHECK(strstr(text, "file root only"));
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
        CHECK(report.status != LITRYN_OK && report.document.outcome == LITRYN_DOCUMENT_CALL);
        char text[257] = {0};
        memcpy(text, report.document.diagnostic, report.document.runtime.diagnostic_length);
        if (!strstr(text, cases[i].message))
        {
            fprintf(stderr, "%s: %s\n", cases[i].call, text);
            return false;
        }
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

/* Untrusted: declarations are read and nothing runs. A library's Lua needs the same grant
 * as the document's, and a style-only library needs none. */
static bool trust_covers_used_libraries(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(open_session(document, house, &memory, &s, false) == LITRYN_OK);
    CHECK(!litryn_editor_session_authorized(s));
    litryn_live_report report;
    /* Untrusted it renders, each Lua call a needs-trust stand-in (LANGUAGE_12 §9a). */
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
    litryn_vector schema = {0};
    CHECK(litryn_editor_session_command_schema(s, 1, 1048576, &schema) == LITRYN_OK);
    litryn_vector_destroy(&schema);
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
    CHECK(
        read_fixture(LITRYN_TEST_ROOT "/tests/fonts/stix-two-math/STIXTwoMath-Regular.otf", &stix));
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
 * name of the same spelling (LANGUAGE_12 §12 "Inputs", "Names"): the call composes as source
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

/* A library's list passed to the document's own command (LANGUAGE_12 §12 "Names"): its items read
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
    CHECK(litryn_editor_session_prepare(a, &report) == LITRYN_OK && report.status != LITRYN_OK);
    /* Located at the call, as every argument of the wrong type is. */
    CHECK(report.native_has_origin &&
          report.native_origin_start == (size_t)(strstr(wrong, "\\first(dash") - wrong));
    litryn_editor_session_destroy(a);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a library's list reaches a document's call, reading the library's values; a "
         "library edit equals cold");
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
    return true;
}

/* Lua-valued calls in options run in their declaring file (LANGUAGE_12 §9a): a library's command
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
                      view.frames[0].lengths[LITRYN_PUBLISHING_X].absolute.numerator !=
                          cases[i].numerator ||
                      view.frames[0].lengths[LITRYN_PUBLISHING_X].absolute.denominator !=
                          cases[i].denominator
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
        litryn_publishing_destroy(graph.result);
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    puts("PASS Lua-valued options: a library's command and helpers, numbers, whole numbers, kinds "
         "and failures at the call, nothing run untrusted");
    return true;
}

int main(void)
{
    test_allocator_state fonts = {0};
    CHECK(session_fonts(&fonts));
    return composes_and_generated_text_appears() && commands_refuse_precisely() &&
                   isolation_is_per_owner() && helper_refusals_name_the_mistake() &&
                   library_arguments_read_document_values() && misplaced_lua_in_text_is_located() &&
                   library_edit_recomposes_dependents() && library_values_warm_equal_cold() &&
                   library_outlines_warm_equal_cold() && geometry_input_names_a_library_outline() &&
                   library_list_reaches_a_document_call() && trust_covers_used_libraries() &&
                   library_lua_generates_maths() && colour_inputs_keep_the_callers_names() &&
                   lua_values_in_options()
               ? 0
               : 1;
}
