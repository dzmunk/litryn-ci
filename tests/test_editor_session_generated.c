/* Generated content: Lua calls, generated notes, figures and visuals, stand-ins, left-out text. */
#include "editor_session_internal.h"
#include "live_session_internal.h"
#include "session_problems.h"
#include "test_editor_session.h"

/* Generated notes (doc.footnote, doc.endnote) pair their marks and bodies by their marks'
 * occurrences: edits that move those occurrences (text before them, an authored note before a
 * generated one, a second generated note) compose as a cold trusted session over the same bytes
 * does, with plans and pages kept and verified or not. */
static bool generated_notes_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char original[] =
        "\\command(fn){ return doc.footnote('A generated note.') }\n"
        "\\command(en, takes: inline){ return doc.endnote{body = doc.forward(body)} }\n"
        "\\paginate(t){\nText\\fn() and\\en{typed} more\\footnote{Authored.}.\n\n"
        "\\endnotes\n}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                  original, sizeof(original) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;
#define RUN(...) \
    do \
    { \
        litryn_editor_command c = {.sequence = ++sequence, \
                                   .revision = litryn_editor_session_state(s).revision, \
                                   __VA_ARGS__}; \
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK && \
              receipt.status == LITRYN_OK); \
    } while (0)
#define EDIT(from, to, text) \
    do \
    { \
        const litryn_editor_source_change change = {(from), (to), (text), strlen(text)}; \
        RUN(.kind = LITRYN_EDITOR_SOURCE_EDIT, .changes = &change, .count = 1); \
    } while (0)
    RUN(.kind = LITRYN_EDITOR_TRUST);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(same_as_cold(s, true, &report));
    const size_t text = (size_t)(strstr(original, "Text") - original);
    static const char *const edits[] = {"Before ", "an\\footnote{Earlier.} ",
                                        "x\\fn() y\\endnote{Authored end.} "};
    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        EDIT(text, text, edits[i]);
        CHECK(litryn_editor_session_trusted(s));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(same_as_cold(s, true, &report));
    }
    /* Undone, the first bytes again. */
    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        RUN(.kind = LITRYN_EDITOR_UNDO);
    }
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(same_as_cold(s, true, &report));
#undef EDIT
#undef RUN
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts(reuse ? "PASS generated notes, kept and verified, compose as a cold session's"
               : "PASS generated notes compose as a cold session's");
    return true;
}

/* Generated figures (doc.figure of a doc.group holding doc.place, LANGUAGE §9) read their
 * picture as its source spelling: edits before them, an authored figure written before one (which
 * renumbers it), a Lua edit moving its caption above it and an undo compose as a cold trusted
 * session over the same bytes does, with plans and pages kept and verified or not. */
static bool generated_figures_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char original[] =
        "\\artwork(chart){\\rectangle(x: 0mm, y: 0mm, width: 20mm, height: 6mm, fill: black)}\n"
        "\\command(fig, inputs: (n: 1), returns: blocks){ return doc.figure{id = 'f' .. n, body = "
        "{doc.group{width = 30 * mm, height = 8 * mm, alt = 'Bars', body = doc.place{'chart'}}, "
        "doc.caption{body = 'Chart ' .. n}}} }\n"
        "\\paginate(t){\nText and \\ref(f2).\n\n\\fig(n: 1)\n\nMore.\n\n\\fig(n: 2)\n}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                  original, sizeof(original) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;
#define RUN(...) \
    do \
    { \
        litryn_editor_command c = {.sequence = ++sequence, \
                                   .revision = litryn_editor_session_state(s).revision, \
                                   __VA_ARGS__}; \
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK && \
              receipt.status == LITRYN_OK); \
    } while (0)
    RUN(.kind = LITRYN_EDITOR_TRUST);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(same_as_cold(s, true, &report));
    const size_t text = (size_t)(strstr(original, "Text") - original);
    const size_t more = (size_t)(strstr(original, "More.") - original);
    const size_t body = (size_t)(strstr(original, "body = {doc.group") - original) + 8;
    const size_t group_end = (size_t)(strstr(original, "}}, doc.caption") - original) + 3;
    const size_t caption_end = (size_t)(strstr(original, "n}}} }") - original) + 2;

    /* Text before both, an authored figure between them, and the caption moved above. */
    const struct
    {
        size_t from, to;
        const char *text;
    } edits[] = {
        {text, text, "Before "},
        {more, more,
         "\\figure(by-hand){\\group(width: 10mm, height: 5mm){\\chart}\\caption{By hand.}}\n\n"},
    };

    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        size_t length = 0;
        const unsigned char *now = litryn_editor_session_bytes(s, &length);
        const size_t shift = i ? strlen(edits[0].text) : 0;
        CHECK(length > edits[i].to + shift && now);
        const litryn_editor_source_change change = {edits[i].from + shift, edits[i].to + shift,
                                                    edits[i].text, strlen(edits[i].text)};
        RUN(.kind = LITRYN_EDITOR_SOURCE_EDIT, .changes = &change, .count = 1);
        CHECK(litryn_editor_session_trusted(s));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(same_as_cold(s, true, &report));
    }
    /* In the Lua: the caption first, so each is set above its picture; trusted again. */
    {
        const char *caption = "doc.caption{body = 'Chart ' .. n}, ";
        char moved[256];
        const size_t group = group_end - body;
        CHECK(group + strlen(caption) < sizeof(moved));
        memcpy(moved, caption, strlen(caption));
        memcpy(moved + strlen(caption), original + body, group - 1);
        moved[strlen(caption) + group - 1] = 0;
        const litryn_editor_source_change change = {body, caption_end, moved, strlen(moved)};
        RUN(.kind = LITRYN_EDITOR_SOURCE_EDIT, .changes = &change, .count = 1);
        CHECK(!litryn_editor_session_trusted(s));
        RUN(.kind = LITRYN_EDITOR_TRUST);
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(same_as_cold(s, true, &report));
    }
    /* Undone, the first bytes again, trusted once more. */
    for (size_t i = 0; i < 3; ++i)
    {
        RUN(.kind = LITRYN_EDITOR_UNDO);
    }
    size_t length = 0;
    const unsigned char *back = litryn_editor_session_bytes(s, &length);
    CHECK(length == sizeof(original) - 1 && !memcmp(back, original, length));
    if (!litryn_editor_session_trusted(s))
    {
        RUN(.kind = LITRYN_EDITOR_TRUST);
    }
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(same_as_cold(s, true, &report));
#undef RUN
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts(reuse ? "PASS generated figures, kept and verified, compose as a cold session's"
               : "PASS generated figures compose as a cold session's");
    return true;
}

/* Trust is bound to the Lua bytes reached (LANGUAGE §9 "Trust"): prose, options and offsets
 * keep it (the digest of the spliced authored result equals the full lowering's the grant read);
 * an edit of a Lua body lapses it until granted again; Lua edited back to the granted bytes is
 * trusted again, and a new grant replaces the old. A grant failing at any allocation grants
 * nothing and leaks nothing. */
static bool trust_follows_lua_bytes(bool reuse)
{
    /* With plans and pages reused and verified, a stand-in's story is never kept for trust. */
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char original[] = "\\lua{function f() return 1 end}\n"
                                   "\\command(g){ return doc.text('x') }\n"
                                   "\\paginate(t){Hello \\g.}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                  original, sizeof(original) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    CHECK(!litryn_editor_session_trusted(s) && !litryn_editor_session_authorized(s));
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;
#define RUN(...) \
    do \
    { \
        litryn_editor_command c = {.sequence = ++sequence, \
                                   .revision = litryn_editor_session_state(s).revision, \
                                   __VA_ARGS__}; \
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK && \
              receipt.status == LITRYN_OK); \
    } while (0)
#define EDIT(from, to, text) \
    do \
    { \
        const litryn_editor_source_change change = {(from), (to), (text), strlen(text)}; \
        RUN(.kind = LITRYN_EDITOR_SOURCE_EDIT, .changes = &change, .count = 1); \
    } while (0)
    /* Opened untrusted, the page renders with stand-ins; granted, the same bytes compose as a
     * cold trusted session's, nothing kept from before the grant. */
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(same_as_cold(s, false, &report));
    RUN(.kind = LITRYN_EDITOR_TRUST);
    CHECK(litryn_editor_session_trusted(s) && litryn_editor_session_authorized(s));
    /* What was composed before the grant is never output, even granted. */
    litryn_vector early = {0};
    CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 16 * 1024 * 1024,
                                      &early) != LITRYN_OK &&
          !early.length);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(same_as_cold(s, true, &report));
    /* Prose, before and after the Lua, and a new line moving every body: trust holds. */
    const size_t hello = (size_t)(strstr(original, "Hello") - original);
    EDIT(hello + 1, hello + 2, "a");
    EDIT(0, 0, "\n\n");
    CHECK(litryn_editor_session_trusted(s));
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    /* A helper's body: asks again; Undo returns the granted bytes and their trust. */
    const size_t one = (size_t)(strstr(original, "return 1") - original) + 2 + 7;
    EDIT(one, one + 1, "2");
    CHECK(!litryn_editor_session_trusted(s) && !litryn_editor_session_authorized(s));
    /* The page renders with its call a needs-trust stand-in (LANGUAGE §9), as a cold
     * untrusted session paints it; nothing is output from it. */
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(same_as_cold(s, false, &report));
    litryn_vector out = {0};
    litryn_native_preflight preflight;
    CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 1 << 20, &out) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_editor_session_preflight(s, report.revision, report.publication, &preflight) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_editor_session_proof(s, report.revision, report.publication, true, 0, 1 << 20,
                                      false, &out) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !out.length);
    RUN(.kind = LITRYN_EDITOR_UNDO);
    CHECK(litryn_editor_session_trusted(s));
    /* Trusted again, the stand-ins are gone: the page is a cold trusted session's. */
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(same_as_cold(s, true, &report));
    /* A command's body likewise; granted again, the earlier bytes are no longer trusted. */
    const size_t x = (size_t)(strstr(original, "'x'") - original) + 2 + 1;
    EDIT(x, x + 1, "y");
    CHECK(!litryn_editor_session_trusted(s));
    RUN(.kind = LITRYN_EDITOR_TRUST);
    CHECK(litryn_editor_session_trusted(s));
    RUN(.kind = LITRYN_EDITOR_UNDO);
    CHECK(!litryn_editor_session_trusted(s));
    RUN(.kind = LITRYN_EDITOR_REDO);
    CHECK(litryn_editor_session_trusted(s));
    /* A new Lua body is new Lua. */
    EDIT(0, 0, "\\lua{function h() end}");
    CHECK(!litryn_editor_session_trusted(s));
#undef EDIT
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    /* A grant failing at an allocation grants nothing. */
    for (size_t fail = 1;; ++fail)
    {
        memory = (test_allocator_state){0};
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                      original, sizeof(original) - 1, NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        memory.fail_on_attempt = memory.attempts + fail;
        litryn_editor_command c = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
        const litryn_result r = litryn_editor_session_execute(s, &c, &receipt);
        const bool failed =
            memory.fail_on_attempt != 0 && memory.attempts >= memory.fail_on_attempt;
        memory.fail_on_attempt = 0;
        if (!failed)
        {
            CHECK(r == LITRYN_OK && receipt.status == LITRYN_OK &&
                  litryn_editor_session_trusted(s));
            litryn_editor_session_destroy(s);
            CHECK(!memory.live_count && !memory.metadata_error);
            break;
        }
        CHECK(!litryn_editor_session_trusted(s));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
#undef RUN
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts("PASS trust is bound to the Lua bytes reached: prose keeps it, Lua asks again");
    return true;
}

/* The current facts equal composing the same bytes cold with `files`, by the default search or the
 * complete one (the reference), with no reuse. */
static bool files_equal_cold(litryn_editor_session *s, const litryn_live_report *warm_report,
                             const litryn_live_file *files, size_t count, bool reference)
{
    size_t length = 0;
    const unsigned char *source = litryn_editor_session_bytes(s, &length);
    test_allocator_state memory = {0};
    litryn_live_native_policy native = session_native;
    native.reference_search = reference;
    native.reuse_plans = false;
    native.verify_pages = false;
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 7, &policy,
                                                  (const char *)source, length, files, count, NULL,
                                                  &cold) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(cold, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    litryn_vector warm = {0}, expected = {0};
    CHECK(litryn_editor_session_facts(s, warm_report->revision, warm_report->publication,
                                      16 * 1024 * 1024, &warm) == LITRYN_OK);
    CHECK(litryn_editor_session_facts(cold, report.revision, report.publication, 16 * 1024 * 1024,
                                      &expected) == LITRYN_OK);
    CHECK(warm.length == expected.length && !memcmp(warm.data, expected.data, expected.length));
    litryn_vector_destroy(&warm);
    litryn_vector_destroy(&expected);
    litryn_editor_session_destroy(cold);
    CHECK(!memory.live_count);
    return true;
}

/* An image file that is there but does not read (a PNG whose data's checksum is damaged, 3216),
 * held at Open (LANGUAGE "Problems and their stand-ins"): the image on a page is left out and the
 * one in text stands as its bytes, each listed once where its file is named; the rest publishes,
 * equal to a cold compile and to the reference. Good bytes at the path clear both. */
static bool file_stand_ins_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char source[] =
        "\\page(p,width:4in,height:4in){\\image(\"images/a.png\",x:1in,y:1in)\n"
        "\\frame(f,x:0.5in,y:2in,width:3in,height:1.5in){Before \\image(\"images/a.png\","
        "height:9pt) after.}}\n";
    unsigned char damaged[sizeof(test_png_bytes)];
    memcpy(damaged, test_png_bytes, sizeof(damaged));
    damaged[sizeof(damaged) - 30] ^= 0xffu; /* In the image data: its checksum fails. */
    const litryn_live_file files[] = {{"images/a.png", 12, damaged, sizeof(damaged)}};
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy, source,
                                                  sizeof(source) - 1, files, 1, NULL,
                                                  &s) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(files_equal_cold(s, &report, files, 1, false) &&
          files_equal_cold(s, &report, files, 1, true));
    litryn_editor_problem out[8];
    const size_t count = litryn_editor_session_problems_from(s, 0, out, 8);
    const size_t page = (size_t)(strstr(source, "\\image") - source);
    const size_t text = (size_t)(strstr(source, "Before \\image") - source) + 7;
    bool on_page = false, in_text = false;
    for (size_t i = 0; i < count; ++i)
    {
        CHECK(out[i].code ==
              LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_IMAGE_DAMAGED);
        on_page |= out[i].from == page;
        in_text |= out[i].from == text;
    }
    if (count != 2 || !on_page || !in_text)
    {
        for (size_t i = 0; i < count; ++i)
        {
            fprintf(stderr, "file stand-in: problem %zu at %zu..%zu\n", out[i].code, out[i].from,
                    out[i].to);
        }
    }
    CHECK(count == 2 && on_page && in_text);
    CHECK(litryn_editor_session_library_supply(s, "images/a.png", test_png_bytes,
                                               sizeof(test_png_bytes)) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    {
        /* A placement past what the good file's pixels print sharply only warns. */
        const size_t now = litryn_editor_session_problems_from(s, 0, out, 8);
        for (size_t i = 0; i < now; ++i)
        {
            CHECK(out[i].code >= LITRYN_PUBLISHING_WARNING_BASE);
        }
    }
    const litryn_live_file good[] = {{"images/a.png", 12, test_png_bytes, sizeof(test_png_bytes)}};
    CHECK(files_equal_cold(s, &report, good, 1, false) &&
          files_equal_cold(s, &report, good, 1, true));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* Files missing, differing from their pins or no usable font (LANGUAGE "Problems and their
 * stand-ins"): an image on a page is left out, one in text stands as its bytes, and a declared face
 * is set in the default family's; each is listed once where its file is named, Dependencies names
 * each file still to supply, and the rest publishes, equal to a cold compile and to the reference.
 * Supplying the files clears every problem. */
static bool missing_files_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char source[] =
        "\\font(\"Serif\", file: \"fonts/serif.ttf\")\n"
        "\\font(\"Serif\", file: \"fonts/serif-bold.ttf\", font-weight: 700)\n"
        "\\font(\"Tinos\", file: \"fonts/tinos.ttf\")\n"
        "\\style(body, font-family: \"Serif\")\n"
        "\\page(p,width:4in,height:4in){\\image(\"images/a.png\",x:1in,y:1in)\n"
        "\\image(\"images/"
        "b.png\",sha256:\"0000000000000000000000000000000000000000000000000000000000"
        "000000\",x:2in,y:1in)\n"
        "\\frame(f,x:0.5in,y:2in,width:3in,height:1.5in){\\block(body){Before "
        "\\image(\"images/a.png\",height:9pt) \\strong{after}.}}}\n";
    litryn_vector tinos;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/tinos/Tinos-Regular.ttf", &tinos));
    static const unsigned char not_font[] = "not a font";
    const litryn_live_file files[] = {{"fonts/serif-bold.ttf", 20, not_font, sizeof(not_font) - 1},
                                      {"fonts/tinos.ttf", 15, tinos.data, tinos.length},
                                      {"images/b.png", 12, test_png_bytes, sizeof(test_png_bytes)}};
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy, source,
                                                  sizeof(source) - 1, files, 3, NULL,
                                                  &s) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(files_equal_cold(s, &report, files, 3, false) &&
          files_equal_cold(s, &report, files, 3, true));

    static const struct
    {
        const char *at;
        size_t code;
    } expected[] = {
        {"\\font(\"Serif\", file: \"fonts/serif.ttf\")", LITRYN_PUBLISHING_HINT_FILE_MISSING},
        {"\\font(\"Serif\", file: \"fonts/serif-bold", LITRYN_PUBLISHING_HINT_FONT_REFUSED},
        {"\\image(\"images/a.png\",x:", LITRYN_PUBLISHING_HINT_FILE_MISSING},
        {"\\image(\"images/b.png\"", LITRYN_PUBLISHING_HINT_FILE_PIN},
        {"\\image(\"images/a.png\",height", LITRYN_PUBLISHING_HINT_FILE_MISSING}};

    litryn_editor_problem out[16];
    const size_t count = litryn_editor_session_problems_from(s, 0, out, 16);
    bool found[5] = {false};
    for (size_t i = 0; i < count; ++i)
    {
        for (size_t e = 0; e < 5; ++e)
        {
            found[e] |= out[i].from == (size_t)(strstr(source, expected[e].at) - source) &&
                        out[i].code == LITRYN_PUBLISHING_HINT_PROBLEM_BASE + expected[e].code;
        }
    }
    if (count != 5 || !found[0] || !found[1] || !found[2] || !found[3] || !found[4])
    {
        for (size_t i = 0; i < count; ++i)
        {
            fprintf(stderr, "missing files: problem %zu at %zu..%zu\n", out[i].code, out[i].from,
                    out[i].to);
        }
    }
    CHECK(count == 5 && found[0] && found[1] && found[2] && found[3] && found[4]);
    litryn_vector json = {0};
    CHECK(litryn_editor_session_library_state(s, litryn_editor_session_state(s).revision, true,
                                              1024 * 1024, &json) == LITRYN_OK &&
          litryn_vector_append(&json, "", 1) == LITRYN_OK);
    const char *listed =
        strstr(json.data, "\"unresolved\":[{\"path\":\"images/a.png\",\"status\":\"missing\"},"
                          "{\"path\":\"images/b.png\",\"status\":\"pin-differs\"},"
                          "{\"path\":\"fonts/serif.ttf\",\"status\":\"missing\"}]");
    if (!listed)
    {
        const char *at = strstr(json.data, "\"unresolved\"");
        fprintf(stderr, "missing files: listed %.300s\n", at ? at : "nothing");
    }
    CHECK(listed);
    litryn_vector_destroy(&json);
    /* What is supplied composes: every problem goes. */
    CHECK(litryn_editor_session_library_supply(s, "fonts/serif.ttf", tinos.data, tinos.length) ==
              LITRYN_OK &&
          litryn_editor_session_library_supply(s, "fonts/serif-bold.ttf", tinos.data,
                                               tinos.length) == LITRYN_OK &&
          litryn_editor_session_library_supply(s, "images/a.png", test_png_bytes,
                                               sizeof(test_png_bytes)) == LITRYN_OK);
    size_t length = 0;
    const char *bytes = (const char *)litryn_editor_session_bytes(s, &length);
    const char *zeros = strstr(bytes, "sha256:\"") + 8;
    unsigned char digest[32];
    char hex[65];
    CHECK(litryn_resource_digest(test_png_bytes, sizeof(test_png_bytes), digest) == LITRYN_OK);
    for (size_t b = 0; b < 32; ++b)
    {
        (void)snprintf(hex + 2 * b, 3, "%02x", digest[b]);
    }
    const litryn_editor_source_change change = {(size_t)(zeros - bytes),
                                                (size_t)(zeros - bytes) + 64, hex, 64};
    const litryn_editor_command repin = {.sequence = 1,
                                         .revision = litryn_editor_session_state(s).revision,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &change,
                                         .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &repin, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    const size_t now = litryn_editor_session_problems_from(s, 0, out, 16);
    for (size_t i = 0; i < now; ++i)
    {
        CHECK(out[i].code >= LITRYN_PUBLISHING_WARNING_BASE);
    }
    const litryn_live_file good[] = {{"fonts/serif.ttf", 15, tinos.data, tinos.length},
                                     {"fonts/serif-bold.ttf", 20, tinos.data, tinos.length},
                                     {"fonts/tinos.ttf", 15, tinos.data, tinos.length},
                                     {"images/a.png", 12, test_png_bytes, sizeof(test_png_bytes)},
                                     {"images/b.png", 12, test_png_bytes, sizeof(test_png_bytes)}};
    CHECK(files_equal_cold(s, &report, good, 5, false) &&
          files_equal_cold(s, &report, good, 5, true));
    litryn_editor_session_destroy(s);
    litryn_vector_destroy(&tinos);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* Names a missing library would give, and a style no declaration gives (LANGUAGE "Problems and
 * their stand-ins"): the `\use` is left out (3002), a dotted name in a style's value whose
 * qualifier names no held library or value is no shared value (3029), its property left out, and
 * an artwork frame's `text-style:` naming no style is left out (3170). The rest publishes, equal
 * to a cold compile and to the reference; supplying the library clears its problems. */
static bool library_names_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char source[] =
        "\\use(house, file: \"styles/house.litryn\")\n"
        "\\style(body, font-size: 10pt, color: house.masthead.ink, space-after: kit.gap)\n"
        "\\artwork(running){\\frame(folio, x: 0.5in, y: 3in, width: 2in, height: 0.3in, "
        "text-style: nosuch){Folio}}\n"
        "\\paginate(s, width: 4in, height: 4in, decorations: [running], text-style: body){First "
        "paragraph.}\n";
    static const char library[] = "\\let(masthead: (gap: 9pt, ink: (r: 140, g: 40, b: 20)))\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy, source,
                                                  sizeof(source) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(files_equal_cold(s, &report, NULL, 0, false) &&
          files_equal_cold(s, &report, NULL, 0, true));

    static const struct
    {
        const char *at;
        size_t code;
    } expected[] = {{"\\use(house", LITRYN_PUBLISHING_HINT_FILE_MISSING},
                    {"house.masthead.ink", LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN},
                    {"kit.gap", LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN},
                    {"nosuch", LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN}};

    litryn_editor_problem out[16];
    size_t count = litryn_editor_session_problems_from(s, 0, out, 16);
    bool found[4] = {false};
    for (size_t i = 0; i < count; ++i)
    {
        for (size_t e = 0; e < 4; ++e)
        {
            found[e] |= out[i].from == (size_t)(strstr(source, expected[e].at) - source) &&
                        out[i].code == LITRYN_PUBLISHING_HINT_PROBLEM_BASE + expected[e].code;
        }
    }
    if (count != 4 || !found[0] || !found[1] || !found[2] || !found[3])
    {
        for (size_t i = 0; i < count; ++i)
        {
            fprintf(stderr, "library names: problem %zu at %zu..%zu\n", out[i].code, out[i].from,
                    out[i].to);
        }
    }
    CHECK(count == 4 && found[0] && found[1] && found[2] && found[3]);

    /* Supplied, the library's names are read: only the names nothing gives remain. */
    CHECK(litryn_editor_session_library_supply(s, "styles/house.litryn", library,
                                               sizeof(library) - 1) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    count = litryn_editor_session_problems_from(s, 0, out, 16);
    CHECK(
        count == 2 &&
        out[0].code == LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN &&
        out[0].from == (size_t)(strstr(source, "kit.gap") - source) &&
        out[1].code == LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN);
    const litryn_live_file supplied[] = {
        {"styles/house.litryn", 19, (const unsigned char *)library, sizeof(library) - 1}};
    CHECK(files_equal_cold(s, &report, supplied, 1, false) &&
          files_equal_cold(s, &report, supplied, 1, true));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* Whether a text of the publication shown stands as it is written for a problem over the source's
 * bytes [from, to): each call of each text is read. */
static bool shown_as_written(const litryn_editor_session *s, size_t from, size_t to)
{
    const litryn_native_publication *const shown = s->live->good.complete;
    const litryn_native_scene *const scene = litryn_native_publication_scene(shown);
    const litryn_native_presentation *text;
    bool written = false;
    for (size_t i = 0; litryn_native_scene_child(scene, i, &text) == LITRYN_OK && !written; ++i)
    {
        litryn_evaluated_snapshot v;
        if (litryn_evaluated_get(litryn_render_frame_semantics(text->frame), &v) != LITRYN_OK)
        {
            continue; /* Not composed yet. */
        }
        const litryn_text_moved moved = litryn_native_publication_story_moved(shown, i);
        litryn_content_cursor at = {0};
        for (size_t k = 0; k < v.call_count && !written; ++k)
        {
            const litryn_content_call c = litryn_content_call_at(v.records.chunks, &at, k);
            const litryn_authored_origin whole = litryn_text_origin_moved(c.whole, moved);
            written = c.problem && !whole.source_entry && whole.start <= from &&
                      to <= whole.start + whole.length;
        }
    }
    return written;
}

/* Whether the list says of each problem of a published session what the pages show: that a command
 * stands as it is written where one of their texts holds the problem's bytes so, and nowhere else;
 * and that the command it is about begins at a backslash, at or before those bytes. For a source of
 * ASCII, whose places are its bytes. */
static bool problems_stand_as_shown(const litryn_editor_session *s)
{
    size_t length;
    const unsigned char *const bytes = litryn_editor_session_bytes(s, &length);
    litryn_editor_problem listed[16];
    const size_t count = litryn_editor_session_problems_from(s, 0, listed, 16);
    CHECK(count < 16);
    bool right = true;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_editor_problem *const p = &listed[i];
        const bool written = shown_as_written(s, p->from, p->to);
        if (written != (p->stands == LITRYN_PROBLEM_CLASS_TEXT) ||
            (p->command != SIZE_MAX && (p->command > p->from || bytes[p->command] != '\\')))
        {
            fprintf(stderr, "problem %zu at %zu..%zu, command at %zu: class %d, %s\n%.*s\n",
                    p->code, p->from, p->to, p->command, (int)p->stands,
                    written ? "shown as written" : "not shown as written", (int)length,
                    (const char *)bytes);
            right = false;
        }
    }
    return right;
}

/* Each problem built to stand in, typed one byte at a time into the middle of a paragraph as a
 * writer types it (LANGUAGE "Problems and their stand-ins"): every revision publishes, equal to a
 * cold compile and to the reference, the finished problem is listed with its code, and the
 * paragraphs around it keep their own structure. Undo returns the clean document, equal to cold. */
static bool stand_ins_equal_cold(bool reuse)
{
    const litryn_live_native_policy own = session_native;
    if (reuse)
    {
        session_keeps(); /* An edit is composed from what the last publication kept. */
        session_native.verify_pages = true;
    }
    static const char original[] = "\\paginate(s){First paragraph, before.\n\nAlpha beta gamma.\n\n"
                                   "Last paragraph, after.}\n";

    static const struct
    {
        const char *typed;
        size_t code;
    } problems[] = {
        {"\\strong{open", 1},              /* Its closer missing at its paragraph's end. */
        {"\\emph{a", 1},                   /* Another inline body, the same recovery. */
        {"^{x", 1},                        /* A prose script. */
        {"\\(x+", 18},                     /* Maths not closed. */
        {"\\ b", 12},                      /* A backslash that begins no command. */
        {"\\strong(x){y}", 2},             /* Syntax that fits nowhere. */
        {"\\nosuch{x\n\ny}", 2005},        /* A call to no command, over two paragraphs. */
        {"{x}", 22},                       /* Braces that open no command's body. */
        {"\\emph{\\heading{H}}", 3321},    /* A heading in a formatting command. */
        {"\\strong{\\verbatim{x}}", 3321}, /* A listing in a formatting command. */
        {"\\cell{x}", 3321},               /* A part outside its whole. */
        {"\\table{\\nosuch}", 3036},       /* A call to no command where no text may stand. */
    };

    for (size_t p = 0; p < sizeof(problems) / sizeof(problems[0]); ++p)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                      original, sizeof(original) - 1, NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        const size_t at = (size_t)(strstr(original, "gamma") - original);
        const size_t typed = strlen(problems[p].typed);
        litryn_u64 sequence = 0;
        for (size_t i = 0; i < typed; ++i)
        {
            const litryn_editor_source_change change = {at + i, at + i, problems[p].typed + i, 1};
            const litryn_editor_command c = {.sequence = ++sequence,
                                             .revision = litryn_editor_session_state(s).revision,
                                             .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                             .changes = &change,
                                             .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
            if (report.phase != LITRYN_LIVE_READY || report.status != LITRYN_OK)
            {
                fprintf(stderr, "%s: refused after %zu bytes\n", problems[p].typed, i + 1);
            }
            CHECK(report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            CHECK(equals_cold(s, &report) && equals_reference(s, &report));
            CHECK(problems_stand_as_shown(s));
        }
        litryn_editor_problem out[8];
        const size_t count = litryn_editor_session_problems_from(s, 0, out, 8);
        bool listed = false;
        for (size_t i = 0; i < count; ++i)
        {
            /* Within its paragraph: a missing closer is at the paragraph's end. */
            listed |= out[i].code == problems[p].code && out[i].from >= at &&
                      out[i].to <= (size_t)(strstr(original, "\n\nLast") - original) + typed;
        }
        if (!listed)
        {
            for (size_t i = 0; i < count; ++i)
            {
                fprintf(stderr, "%s: problem %zu at %zu..%zu\n", problems[p].typed, out[i].code,
                        out[i].from, out[i].to);
            }
        }
        CHECK(listed);
        for (size_t i = 0; i < typed; ++i)
        {
            const litryn_editor_command undo = {.sequence = ++sequence,
                                                .revision = litryn_editor_session_state(s).revision,
                                                .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
            if (length == sizeof(original) - 1 && !memcmp(bytes, original, length))
            {
                break; /* One Undo step may hold several typed bytes. */
            }
        }
        CHECK(bytes_are(s, original));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
              litryn_editor_session_problems_from(s, 0, out, 8) == 0);
        CHECK(equals_cold(s, &report) && equals_reference(s, &report));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    session_native = own;
    return true;
}

/* A problem as long as a chapter, which every text behind a brace just typed is, takes no longer to
 * set than the text it holds: its lines may break between the same words. */
static bool long_problem_set_as_text(void)
{
    static const char sentence[] =
        "The harbour office keeps the tide tables of the year in one long drawer. ";
    char source[8192];
    size_t edges[2] = {0};
    for (size_t problem = 0; problem < 2; ++problem)
    {
        size_t length = (size_t)snprintf(source, sizeof(source), "\\paginate(s){%s",
                                         problem ? "\\nosuch{" : "");
        for (size_t i = 0; i < 60; ++i, length += sizeof(sentence) - 1)
        {
            memcpy(source + length, sentence, sizeof(sentence) - 1);
        }
        length += (size_t)snprintf(source + length, sizeof(source) - length, "End.%s}\n",
                                   problem ? "}" : "");
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                      source, length, NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        edges[problem] = report.optimizer_edges;
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    if (!edges[0] || edges[1] > 2 * edges[0])
    {
        fprintf(stderr, "%zu edges searched in a problem, %zu in its text alone\n", edges[1],
                edges[0]);
    }
    CHECK(edges[0] && edges[1] <= 2 * edges[0]);
    return true;
}

/* A text stays on its page whatever else stands on a line of its declaration (FRONTEND "The
 * root"): a brace too many after it is one problem, and so is text before it. */
static bool declarations_share_lines(void)
{
    static const struct
    {
        const char *source;
        size_t code, from; /* Of its one problem, 0 for none. */
    } cases[] = {
        {"\\paginate(t){One.}}\n", 2, 18},
        {"\\paginate(t){One.}} \\style(a)\n", 2, 18},
        {"Words. \\paginate(t){One.}\n", 3005, 0},
        {"\\document(font-size: 12pt) \\paginate(t){One.}\n", 0, 0},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                      cases[i].source, strlen(cases[i].source),
                                                      NULL, 0, NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
        CHECK(
            one_problem_says(s, &report, cases[i].code, cases[i].from, cases[i].code ? "" : NULL));
        CHECK(report.selected_lines == 1);
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

/* Each problem outside text that the graph stands in for by leaving out what it is in, and one
 * in text that evaluation finds, typed one byte at a time as a writer types it (LANGUAGE "Problems
 * and their stand-ins"): an option of a style, of the document and of a page's object, a
 * declaration and an object of a page tree, a call in text with a value in error, a length
 * typed without its unit or with one no value has, a style's value only composition reads, and
 * a second \\document.
 * Every revision publishes, equal to a cold compile and to the reference, with and without
 * reuse; the finished problem is listed with its code where it stands, export refuses the
 * document until asked to write it anyway, and Undo returns the clean document. */
static bool left_out_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char original[] =
        "\\style(body, font-size: 10pt)\n\\document(style: body)\n\n"
        "\\page(p, width: 4in, height: 4in){\n"
        "  \\rectangle(x: 1in, y: 1in, width: 1in, height: 1in, fill: black)\n}\n\n"
        "\\paginate(s, header: {Head.}){First paragraph.\n\nLast paragraph.}\n";

    static const struct
    {
        const char *after, *typed;
        size_t code;
    } problems[] = {
        {"font-size: 10pt", ", colr: red", 3018},            /* A style's unknown option. */
        {"style: body", ", nosuch: 1", 3018},                /* The document's. */
        {"height: 1in", ", nosuch: 2", 3018},                /* A page object's. */
        {"(style: body)\n", "\\style(fill: red)\n", 3041},   /* A style with no name. */
        {"fill: black)\n", "  \\rectangle(x: 1in)\n", 3014}, /* An object without its size. */
        /* A call in text whose value only composition reads: the call stands as its bytes. */
        {"{First", " \\format(font-weight: red){y}", 3035},
        {"{Head", " \\color(nocolour){y}", 3035}, /* A header's text likewise. */
        /* A length typed without its unit, and with a unit no value has: the option is left out,
         * and with it the object it leaves without its size, one problem. */
        {"fill: black)\n", "  \\rectangle(x: 1in, y: 1in, width: 1in, height: 2)\n", 3331},
        {"fill: black)\n", "  \\rectangle(x: 1in, y: 1in, width: 1in, height: 2i)\n", 3332},
        /* A value of the document's style that only composition reads: its option is left out
         * of the style, as if not written. */
        {"font-size: 10pt", ", align: sideways", 3035},
        /* A second \\document: the first configures, the later one is left out. */
        {"(style: body)\n", "\\document(font-size: 20pt)\n", 3317},
        /* A brace too many after a text, which stays. */
        {"Last paragraph.}", "}", 2},
        /* A call to no command as a value, of a style, of an object and in text. */
        {"font-size: 10pt", ", space-after: \\gap()", 3036},
        {"fill: black)\n", "  \\rectangle(x: \\gap(), y: 1in, width: 1in, height: 1in)\n", 3036},
        {"{First", "\n\n\\block(space-before: \\gap(n: 2)){y}\n\n", 3036},
        /* One only the text reads, of a style and of the document. */
        {"font-size: 10pt", ", caps: \\gap()", 3036},
        {"style: body", ", color: \\gap()", 3036},
    };

    /* Where the page marks each object left out (LANGUAGE "Problems and their stand-ins"): the
     * point its x and y give, y unread as 0, or with its height unread. */
    const litryn_i64 inch = INT64_C(1) << 32;
    const litryn_i64 marks[][4] = {{0},
                                   {0},
                                   {0},
                                   {0},
                                   {inch, 0, inch, 0},
                                   {0},
                                   {0},
                                   {inch, inch, inch, inch},
                                   {inch, inch, inch, inch},
                                   {0},
                                   {0},
                                   {0},
                                   {0},
                                   {0},
                                   {0},
                                   {0},
                                   {0}};

    for (size_t p = 0; p < sizeof(problems) / sizeof(problems[0]); ++p)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                      original, sizeof(original) - 1, NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        const size_t at =
            (size_t)(strstr(original, problems[p].after) - original) + strlen(problems[p].after);
        const size_t typed = strlen(problems[p].typed);
        litryn_u64 sequence = 0;
        for (size_t i = 0; i < typed; ++i)
        {
            const litryn_editor_source_change change = {at + i, at + i, problems[p].typed + i, 1};
            const litryn_editor_command c = {.sequence = ++sequence,
                                             .revision = litryn_editor_session_state(s).revision,
                                             .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                             .changes = &change,
                                             .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
            if (report.phase != LITRYN_LIVE_READY || report.status != LITRYN_OK)
            {
                fprintf(stderr, "%s: refused after %zu bytes\n", problems[p].typed, i + 1);
            }
            CHECK(report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            CHECK(equals_cold(s, &report) && equals_reference(s, &report));
            CHECK(problems_stand_as_shown(s));
        }
        litryn_editor_problem out[8];
        const size_t count = litryn_editor_session_problems_from(s, 0, out, 8);
        bool listed = false;
        for (size_t i = 0; i < count; ++i)
        {
            listed |=
                out[i].code == problems[p].code && out[i].from >= at && out[i].to <= at + typed;
        }
        if (!listed)
        {
            for (size_t i = 0; i < count; ++i)
            {
                fprintf(stderr, "%s: problem %zu at %zu..%zu\n", problems[p].typed, out[i].code,
                        out[i].from, out[i].to);
            }
        }
        CHECK(listed);
        /* Only an object of a page is marked there, on its page in the page's coordinates. */
        for (size_t i = 0; i < count; ++i)
        {
            const bool object = marks[p][0] != 0;
            if (out[i].marked != object ||
                (object && (out[i].page != 0 || out[i].frame != SIZE_MAX ||
                            memcmp(out[i].box, marks[p], sizeof(marks[p])))))
            {
                fprintf(stderr, "%s: problem %zu marked %d on page %zu at %lld %lld %lld %lld\n",
                        problems[p].typed, out[i].code, out[i].marked, out[i].page,
                        (long long)out[i].box[0], (long long)out[i].box[1],
                        (long long)out[i].box[2], (long long)out[i].box[3]);
                CHECK(false);
            }
        }
        litryn_live_snapshot shown;
        CHECK(litryn_editor_session_snapshot(s, &shown) == LITRYN_OK);
        litryn_vector file = {0};
        CHECK(litryn_editor_session_proof(s, shown.revision, shown.publication, true, SIZE_MAX,
                                          SIZE_MAX, false,
                                          &file) == LITRYN_ERROR_INVALID_ARGUMENT &&
              !file.data);
        CHECK(litryn_editor_session_proof(s, shown.revision, shown.publication, true, SIZE_MAX,
                                          SIZE_MAX, true, &file) == LITRYN_OK &&
              file.length > 8 && !memcmp(file.data, "%PDF-1.7", 8));
        litryn_vector_destroy(&file);
        for (size_t i = 0; i < typed; ++i)
        {
            const litryn_editor_command undo = {.sequence = ++sequence,
                                                .revision = litryn_editor_session_state(s).revision,
                                                .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
            if (length == sizeof(original) - 1 && !memcmp(bytes, original, length))
            {
                break;
            }
        }
        CHECK(bytes_are(s, original));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        const size_t after = litryn_editor_session_problems_from(s, 0, out, 8);
        for (size_t i = 0; i < after; ++i)
        {
            fprintf(stderr, "%s undone: problem %zu at %zu..%zu\n", problems[p].typed, out[i].code,
                    out[i].from, out[i].to);
        }
        CHECK(!after);
        CHECK(equals_cold(s, &report) && equals_reference(s, &report));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

/* A left-out object of a page is boxed where it stood (LANGUAGE "Problems and their stand-ins"):
 * an image given both width and height (3013) in a group moved by x and y is marked at the box
 * its own x, y, width and height give there, on its page in the page's coordinates. */
static bool left_out_marks_where_it_stood(void)
{
    static const char source[] = "\\page(p,width:5in,height:5in){\\group(x:1in,y:1in){"
                                 "\\image(\"images/a.png\",x:1in,y:1in,width:2in,height:1in)}}\n";
    const litryn_live_file files[] = {{"images/a.png", 12, test_png_bytes, sizeof(test_png_bytes)}};
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy, source,
                                                  sizeof(source) - 1, files, 1, NULL,
                                                  &s) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    litryn_editor_problem out[4];
    const size_t count = litryn_editor_session_problems_from(s, 0, out, 4);
    const litryn_i64 inch = INT64_C(1) << 32;
    const litryn_i64 box[4] = {2 * inch, 2 * inch, 4 * inch, 3 * inch};
    if (count != 1 || out[0].code != 3013 || !out[0].marked || out[0].page != 0 ||
        out[0].frame != SIZE_MAX || memcmp(out[0].box, box, sizeof(box)))
    {
        for (size_t i = 0; i < count; ++i)
        {
            fprintf(stderr, "problem %zu marked %d on page %zu at %lld %lld %lld %lld\n",
                    out[i].code, out[i].marked, out[i].page, (long long)out[i].box[0],
                    (long long)out[i].box[1], (long long)out[i].box[2], (long long)out[i].box[3]);
        }
        CHECK(false);
    }
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* Each paragraph composition sets without what it cannot take, typed one byte at a time as a
 * writer types it (LANGUAGE "Problems and their stand-ins"): lanes and a span in a thread whose
 * frames' columns differ stand in as a plain paragraph. Every revision publishes, equal to a cold
 * compile and to the reference, with and without reuse; the problem is listed with its code at the
 * paragraph's text, and stays there, moved with it, when the story before it is edited; export
 * refuses the document until asked to write it anyway, and Undo returns the clean document. */
static bool layout_stand_ins_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char written[] =
        "\\style(body, font-size: 10pt)\n\\document(style: body)\n"
        "%s\\style(wide, font-size: 10pt%s)\n\n"
        "\\page(p, width: 8in, height: 8in){\n"
        "  \\frame(a, x: 1in, y: 1in, width: 6in, height: 1in)\n"
        "  \\frame(f, x: 1in, y: 3in, width: 6in, height: 2in, columns: %u)\n"
        "  \\frame(g, x: 1in, y: 5.5in, width: 5in, height: 2in, columns: %u)\n}\n\n"
        "\\story(one, through: [a]){First story.}\n\n"
        "\\story(two, through: [f, g]){\\block(wide){Alpha beta gamma.}\n\nLast paragraph.}\n";

    static const struct
    {
        const char *typed;
        size_t code;
        unsigned columns[2]; /* The two frames'. */
        bool led;            /* With a first line in a style of its own. */
    } problems[] = {
        {", split: 2", 3082, {2, 3}, false},  /* Lanes in frames whose columns differ. */
        {", span: all", 3085, {2, 3}, false}, /* A span in frames of other columns. */
        {", span: all", 3085, {3, 2}, false}, /* Of more than a later frame has. */
        {", span: all", 3085, {3, 2}, true},
    };

    for (size_t p = 0; p < sizeof(problems) / sizeof(problems[0]); ++p)
    {
        char original[sizeof(written) + 64];
        const int size = snprintf(original, sizeof(original), written,
                                  problems[p].led ? "\\style(lead, font-size: 10pt)\n" : "",
                                  problems[p].led ? ", first-line-style: lead" : "",
                                  problems[p].columns[0], problems[p].columns[1]);
        CHECK(size > 0 && (size_t)size < sizeof(original));
        const size_t at = (size_t)(strstr(original, ")\n\n\\page") - original);
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                      original, (size_t)size, NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        const size_t typed = strlen(problems[p].typed);
        litryn_u64 sequence = 0;
        for (size_t i = 0; i < typed; ++i)
        {
            const litryn_editor_source_change change = {at + i, at + i, problems[p].typed + i, 1};
            const litryn_editor_command c = {.sequence = ++sequence,
                                             .revision = litryn_editor_session_state(s).revision,
                                             .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                             .changes = &change,
                                             .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
            if (report.phase != LITRYN_LIVE_READY || report.status != LITRYN_OK)
            {
                fprintf(stderr, "%s: refused after %zu bytes\n", problems[p].typed, i + 1);
            }
            CHECK(report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            CHECK(equals_cold(s, &report) && equals_reference(s, &report));
        }
        /* Listed at the paragraph's text; then the story before it edited, still there. */
        for (size_t edit = 0; edit < 2; ++edit)
        {
            const size_t alpha =
                (size_t)(strstr(original, "Alpha") - original) + typed + (edit ? 1 : 0);
            litryn_editor_problem out[8];
            const size_t count = litryn_editor_session_problems_from(s, 0, out, 8);
            bool listed = false;
            for (size_t i = 0; i < count; ++i)
            {
                listed |=
                    out[i].code == problems[p].code && out[i].from <= alpha && alpha < out[i].to;
            }
            if (!listed || count != 1)
            {
                for (size_t i = 0; i < count; ++i)
                {
                    fprintf(stderr, "%s: problem %zu at %zu..%zu, Alpha at %zu\n",
                            problems[p].typed, out[i].code, out[i].from, out[i].to, alpha);
                }
            }
            CHECK(listed && count == 1);
            /* Marked where it is set: its lines in frame f, its first, on the page. */
            const litryn_i64 inch = INT64_C(1) << 32;
            if (!out[0].marked || out[0].page != 0 || out[0].frame != 1 || out[0].box[0] != inch ||
                out[0].box[1] != 3 * inch || out[0].box[2] <= out[0].box[0] ||
                out[0].box[3] <= out[0].box[1] || out[0].box[3] > 5 * inch)
            {
                fprintf(stderr, "%s: marked %d on page %zu, frame %zu at %lld %lld %lld %lld\n",
                        problems[p].typed, out[0].marked, out[0].page, out[0].frame,
                        (long long)out[0].box[0], (long long)out[0].box[1],
                        (long long)out[0].box[2], (long long)out[0].box[3]);
                CHECK(false);
            }
            if (edit)
            {
                break;
            }
            const size_t first = (size_t)(strstr(original, "First") - original) + typed;
            const litryn_editor_source_change change = {first, first, "x", 1};
            const litryn_editor_command c = {.sequence = ++sequence,
                                             .revision = litryn_editor_session_state(s).revision,
                                             .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                             .changes = &change,
                                             .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            CHECK(equals_cold(s, &report) && equals_reference(s, &report));
        }
        litryn_live_snapshot shown;
        CHECK(litryn_editor_session_snapshot(s, &shown) == LITRYN_OK);
        litryn_vector file = {0};
        CHECK(litryn_editor_session_proof(s, shown.revision, shown.publication, true, SIZE_MAX,
                                          SIZE_MAX, false,
                                          &file) == LITRYN_ERROR_INVALID_ARGUMENT &&
              !file.data);
        CHECK(litryn_editor_session_proof(s, shown.revision, shown.publication, true, SIZE_MAX,
                                          SIZE_MAX, true, &file) == LITRYN_OK &&
              file.length > 8 && !memcmp(file.data, "%PDF-1.7", 8));
        litryn_vector_destroy(&file);
        for (size_t i = 0; i <= typed; ++i)
        {
            const litryn_editor_command undo = {.sequence = ++sequence,
                                                .revision = litryn_editor_session_state(s).revision,
                                                .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
            if (length == (size_t)size && !memcmp(bytes, original, length))
            {
                break;
            }
        }
        CHECK(bytes_are(s, original));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_editor_problem out[8];
        CHECK(!litryn_editor_session_problems_from(s, 0, out, 8));
        CHECK(equals_cold(s, &report) && equals_reference(s, &report));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

/* Text a wrap cannot be set beside is set as if no wrap reached it (LANGUAGE "Problems and their
 * stand-ins"), typed one byte at a time: a drop cap (3162), a first line's style (3163) or lanes
 * (3122) in text beside a wrap. Every revision publishes, equal to a cold compile and to the
 * reference, with and without reuse; the problem is listed at the paragraph's text and boxed at
 * its lines; and Undo returns the clean document. */
static bool wrap_stand_ins_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char original[] =
        "\\style(body, font-size: 10pt)\n\\document(style: body)\n"
        "\\style(lead, font-size: 10pt)\n\\style(f, font-size: 8pt)\n\n"
        "\\page(p, width: 8in, height: 8in){\n"
        "  \\frame(f, x: 1in, y: 1in, width: 6in, height: 3in, columns: 2)\n"
        "  \\rectangle(x: 1in, y: 1in, width: 1in, height: 1in, fill: black, wrap: bounds)\n}\n\n"
        "\\story(two, through: [f]){\\block(lead){Alpha beta gamma delta epsilon zeta eta theta "
        "iota kappa lambda.}\n\nLast paragraph.}\n";

    static const struct
    {
        const char *typed;
        size_t code;
    } problems[] = {
        {", drop-cap: 2", 3162},         /* A drop cap beside a wrap. */
        {", first-line-style: f", 3163}, /* A first line's style beside it. */
        {", split: 2", 3122},            /* Lanes beside it. */
    };

    const size_t at = (size_t)(strstr(original, "(lead, font-size: 10pt") - original) +
                      strlen("(lead, font-size: 10pt");
    for (size_t p = 0; p < sizeof(problems) / sizeof(problems[0]); ++p)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                      original, sizeof(original) - 1, NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        const size_t typed = strlen(problems[p].typed);
        litryn_u64 sequence = 0;
        for (size_t i = 0; i < typed; ++i)
        {
            const litryn_editor_source_change change = {at + i, at + i, problems[p].typed + i, 1};
            const litryn_editor_command c = {.sequence = ++sequence,
                                             .revision = litryn_editor_session_state(s).revision,
                                             .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                             .changes = &change,
                                             .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
            if (report.phase != LITRYN_LIVE_READY || report.status != LITRYN_OK)
            {
                fprintf(stderr, "%s: refused after %zu bytes (phase %d, hint %d, status %d)\n",
                        problems[p].typed, i + 1, (int)report.phase, (int)report.publishing_hint,
                        (int)report.status);
            }
            CHECK(report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            CHECK(equals_cold(s, &report) && equals_reference(s, &report));
        }
        const size_t alpha = (size_t)(strstr(original, "Alpha") - original) + typed;
        litryn_editor_problem out[8];
        const size_t count = litryn_editor_session_problems_from(s, 0, out, 8);
        bool listed = false;
        for (size_t i = 0; i < count; ++i)
        {
            listed |= out[i].code == problems[p].code && out[i].from <= alpha &&
                      alpha < out[i].to && out[i].marked && out[i].page == 0 && out[i].frame == 0;
        }
        if (!listed)
        {
            for (size_t i = 0; i < count; ++i)
            {
                fprintf(stderr, "%s: problem %zu at %zu..%zu, Alpha at %zu, marked %d\n",
                        problems[p].typed, out[i].code, out[i].from, out[i].to, alpha,
                        out[i].marked);
            }
        }
        CHECK(listed);
        for (size_t i = 0; i < typed; ++i)
        {
            const litryn_editor_command undo = {.sequence = ++sequence,
                                                .revision = litryn_editor_session_state(s).revision,
                                                .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
            if (length == sizeof(original) - 1 && !memcmp(bytes, original, length))
            {
                break;
            }
        }
        CHECK(bytes_are(s, original));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        /* The unused style's warning stays: no error does. */
        const size_t left = litryn_editor_session_problems_from(s, 0, out, 8);
        for (size_t i = 0; i < left; ++i)
        {
            CHECK(out[i].code >= LITRYN_PUBLISHING_WARNING_BASE);
        }
        CHECK(equals_cold(s, &report) && equals_reference(s, &report));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

/* A wrap found only once the text is composed stands in as the others do: one reaching into its
 * column's footnotes (3159), at the note's text, the notes standing as if it did not and the text
 * above going around it; and lines an object at a column's top moves into a wrap (3160), at the
 * object, the text set again as if no wrap reached it. An object at a
 * column's top in text with footnotes (3096), and one at a column's top or bottom written in a
 * footnote (3305) or a table's cell (3419), at its `anchor`, stands at its anchor line; a list
 * nested past eight levels (2002) stands as its bytes, and a footnote's paragraph with a break or
 * a span (3090) or a table (3418) is set as a plain paragraph of the note, and a turned cell
 * holding what turned text cannot is set upright (3155), and a table's rows stand without its
 * header and footer rows where these leave them no room (3089), and what no column has room for
 * runs over a column's foot, or parts from what it is kept with (3091), and a margin note leaving
 * its page is left out (3107), and an object with a wrap written last in its text takes its own
 * line as with no wrap (3352). Each publishes, equal to a cold compile and to the reference, with
 * the problem listed where it stands. */
static bool text_stand_ins_equal_cold(void)
{
    session_native.reuse_plans = true;
    session_native.verify_pages = true;
#define EDGE_LOREM \
    "Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do eiusmod tempor incididunt " \
    "ut labore et dolore magna aliqua. Ut enim ad minim veniam, quis nostrud exercitation.\n\n"
#define TABLE_FRAMES \
    "\\page(p,width:5in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:4in,height:1in)\n" \
    "\\frame(b,x:0.5in,y:2in,width:4in,height:1in)}\n"
#define TABLE_ROWS \
    "\\row{A | B}\n\\row{C | D}\n\\row{E | F}\n\\row{G | H}\n\\row{I | J}\n\\row{K | L}\n" \
    "\\row{M | N}\n\\row{O | P}"

    static const struct
    {
        const char *source, *at;
        size_t code;
    } cases[] = {
        {"\\page(p,width:5in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)\n"
         "\\rectangle(x:2.5in,y:3in,width:2in,height:0.4in,wrap:bounds)}\n"
         "\\story(s,through:[a]){Text\\footnote{A note.}.}\n",
         "A note", 3159},
        {"\\document(orphans:0,widows:0)\n"
         "\\artwork(tag){\\rectangle(x:0in,y:0in,width:1in,height:0.6in)}\n"
         "\\page(p,width:5in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)\n"
         "\\rectangle(x:2.5in,y:1.3in,width:2in,height:0.6in,wrap:bounds)}\n"
         "\\page(q,width:5in,height:4in){\\frame(b,x:0.5in,y:0.5in,width:4in,height:3in)}\n"
         "\\story(s,through:[a,b]){" EDGE_LOREM EDGE_LOREM
         "\\group(anchor:top,width:1in,height:0.6in){\\tag}\n\n" EDGE_LOREM "End.}\n",
         "\\group(anchor:top", 3160},
        {"\\page(p,width:5in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)}\n"
         "\\story(s,through:[a]){Text\\footnote{A note.}.\n\n\\group(anchor:top,width:1in,"
         "height:0.5in){\\rectangle(x:0in,y:0in,width:1in,height:0.5in,fill:black)}\n\nMore.}\n",
         "\\group(anchor:top", 3096},
        {"\\page(p,width:5in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)}\n"
         "\\story(s,through:[a]){Text\\footnote{A note.\n\n\\group(anchor:top,width:1in,"
         "height:0.5in){\\rectangle(x:0in,y:0in,width:1in,height:0.5in,fill:black)}\n\nMore.}"
         ".}\n",
         "top,width", 3305},
        {"\\page(p,width:5in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)}\n"
         "\\story(s,through:[a]){Before.\n\n\\table{\\row{\\cell{In a cell.\n\n"
         "\\group(anchor:bottom,width:1in,height:0.5in){\\rectangle(x:0in,y:0in,width:1in,"
         "height:0.5in,fill:black)}\n\nAfter it.} | b}}\n\nMore.}\n",
         "bottom,width", 3419},
        /* A footnote's paragraph with a break or a span (3090), or a table (3418), is set without
         * it. */
        {"\\page(p,width:5in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)}\n"
         "\\story(s,through:[a]){Text\\footnote{A note.\n\n\\block(break-before:column){"
         "Broken.}}.}\n",
         "Broken", 3090},
        {"\\page(p,width:5in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in,"
         "columns:2)}\n\\story(s,through:[a]){Text\\footnote{A note.\n\n\\block(span:all){"
         "Spanning.}}.}\n",
         "Spanning", 3090},
        {"\\page(p,width:5in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)}\n"
         "\\story(s,through:[a]){Text\\footnote{A note.\n\n\\table{\\row{left | right}}}.}\n",
         "left", 3418},
        /* A turned cell holding a list, or turned a quarter holding a footnote's mark or a drop
         * cap, or more lines than fit across it, is set upright (3155). */
        {"\\page(p,width:5in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)}\n"
         "\\story(s,through:[a]){Before.\n\n\\table{\\row{\\cell(rotation:90deg){"
         "\\list{\\item{Listed}}} | b}}\n\nAfter.}\n",
         "Listed", 3155},
        {"\\page(p,width:5in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)}\n"
         "\\story(s,through:[a]){Before.\n\n\\table{\\row{\\cell(rotation:90deg){"
         "Noted\\footnote{n}} | b}}\n\nAfter.}\n",
         "Noted", 3155},
        {"\\page(p,width:5in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)}\n"
         "\\story(s,through:[a]){Before.\n\n\\table{\\row{a | \\cell(rotation:270deg){"
         "\\block(drop-cap:2){Capped\\newline()text}}}}\n\nAfter.}\n",
         "Capped", 3155},
        {"\\page(p,width:5in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)}\n"
         "\\story(s,through:[a]){Before.\n\n\\table(column-widths:[0.4in,1fr,0.4in]){"
         "\\row{\\cell(rotation:90deg){One\\newline()line} | b | \\cell(rotation:270deg){"
         "Deep\n\nas\n\nthree}}\n\\row{\\cell(rotation:90deg){Of\\newline()four\\newline()"
         "lines\\newline()here} | b | c}}\n\nAfter.}\n",
         "Deep", 3155},
        /* A header row taller than a frame runs over its foot (3091); one that leaves no room for
         * a row below it stands once, where written, and the rows without it (3089). */
        {TABLE_FRAMES
         "\\story(s,through:[a,b]){Before.\n\n\\table(header-rows:1){"
         "\\row{Head\\newline()1\\newline()2\\newline()3\\newline()4\\newline()5\\newline()6"
         "\\newline()7\\newline()8 | h}\n" TABLE_ROWS "}\n\nAfter.}\n",
         "Head", 3091},
        {TABLE_FRAMES "\\story(s,through:[a,b]){\\table(header-rows:1){"
                      "\\row{Head\\newline()1\\newline()2\\newline()3 | h}\n" TABLE_ROWS
                      "}\n\nAfter.}\n",
         "A | B", 3089},
        /* A keep that no column honours is given up (3091): a lead kept with ten lines, in columns
         * of nine. */
        {"\\style(base,leading:14pt,space-before:0pt,space-after:0pt)\n"
         "\\paginate(a,width:3in,height:2.4in,margin:0.25in,columns:2,gutter:0.2in){Before.\n\n"
         "\\block(base,break-before:page,keep-with-next:10){Lead}\n\n"
         "\\block(base){one\\newline()two\\newline()three\\newline()four"
         "\\newline()five\\newline()six\\newline()seven\\newline()eight\\newline()nine"
         "\\newline()ten}\n\nAfter.\n}\n",
         "Lead", 3091},
        /* Rows above a footer row that leaves them no room on a page it stands on again. */
        {"\\paginate(t,width:3.2in,height:3.2in,margin:0.3in){"
         "\\table(footer-rows:1,cell-inset:0pt){\\row(min-height:30pt){a | b}\n"
         "\\row(min-height:45pt){c | d}\n"
         "\\row(min-height:30pt){e\\footnote{" EDGE_LOREM EDGE_LOREM EDGE_LOREM "Noted.} | f}\n"
         "\\row{\\cell(row-span:2){One\\newline()two\\newline()three\\newline()four"
         "\\newline()five\\newline()six\\newline()seven} | b}\n\\row{c}\n"
         "\\row(min-height:110pt){Foot | foot}}}\n",
         "One", 3089},
        /* A margin note leaving its page is left out (3107), and one written last in its text
         * stands beside its own line (3107). */
        {"\\page(p,width:5in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)}\n"
         "\\story(s,through:[a]){Before.\n\n\\group(anchor:outside,width:2in,height:0.5in){"
         "\\rectangle(x:0in,y:0in,width:2in,height:0.5in,fill:black)}\n\nAfter.}\n",
         "\\group(anchor:outside", 3107},
        {"\\page(p,width:5in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)}\n"
         "\\story(s,through:[a]){Before.\n\n\\group(anchor:outside,width:0.3in,height:0.3in){"
         "\\rectangle(x:0in,y:0in,width:0.3in,height:0.3in,fill:black)}}\n",
         "\\group(anchor:outside", 3107},
        /* An object with a wrap written last in its text takes its own line, standing in it as
         * with no wrap, its wrap moving no text (3352). */
        {"\\page(p,width:5in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)}\n"
         "\\story(s,through:[a]){Before.\n\n\\group(anchor:top,width:1in,height:0.5in,"
         "wrap:bounds){\\rectangle(x:0in,y:0in,width:1in,height:0.5in,fill:black)}}\n",
         "\\group(anchor:top", 3352},
        {"\\page(p,width:5in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in,"
         "columns:2)}\n\\story(s,through:[a]){Before.\n\n\\group(anchor:above,width:1in,"
         "height:0.5in,wrap:jump,wrap-gap:6pt){\\rectangle(x:0in,y:0in,width:1in,height:0.5in,"
         "fill:black)}}\n",
         "\\group(anchor:above", 3352},
        /* A list nested nine deep stands as its bytes, at the ninth list (2002). */
        {"\\paginate(t){Before.\n\n\\list{\\item{L1\n\n\\list{\\item{L2\n\n\\list{\\item{"
         "L3\n\n\\list{\\item{L4\n\n\\list{\\item{L5\n\n\\list{\\item{L6\n\n\\list{\\item{"
         "L7\n\n\\list{\\item{L8\n\n\\list{\\item{L9\n\ndeep}}}}}}}}}}}}}}}}}}\n\nAfter.}\n",
         "\\list{\\item{L9", 2002},
    };

    /* The header row grown past a frame by one edit runs over its foot; undone, it repeats again.
     */
    static const char repeating[] =
        TABLE_FRAMES "\\story(s,through:[a,b]){Before.\n\n"
                     "\\table(header-rows:1){\\row{Head | h}\n" TABLE_ROWS "}\n\nAfter.}\n";
#undef TABLE_ROWS
#undef TABLE_FRAMES
#undef EDGE_LOREM
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                      repeating, sizeof(repeating) - 1, NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_editor_problem out[8];
        CHECK(!litryn_editor_session_problems_from(s, 0, out, 8));
        static const char grown[] =
            "\\newline()1\\newline()2\\newline()3\\newline()4\\newline()5\\newline()6"
            "\\newline()7\\newline()8";
        const size_t head = (size_t)(strstr(repeating, "Head") - repeating);
        const litryn_editor_source_change change = {head + 4, head + 4, grown, sizeof(grown) - 1};
        const litryn_editor_command c = {.sequence = 1,
                                         .revision = litryn_editor_session_state(s).revision,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &change,
                                         .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(equals_cold(s, &report) && equals_reference(s, &report));
        const size_t count = litryn_editor_session_problems_from(s, 0, out, 8);
        CHECK(count == 1 && out[0].code == 3091 && out[0].from <= head && head < out[0].to);
        const litryn_editor_command undo = {.sequence = 2,
                                            .revision = litryn_editor_session_state(s).revision,
                                            .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && bytes_are(s, repeating));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(equals_cold(s, &report) && equals_reference(s, &report));
        CHECK(!litryn_editor_session_problems_from(s, 0, out, 8));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); ++k)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                      cases[k].source, strlen(cases[k].source),
                                                      NULL, 0, NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        const litryn_result prepared = litryn_editor_session_prepare(s, &report);
        if (prepared != LITRYN_OK || report.phase != LITRYN_LIVE_READY ||
            report.status != LITRYN_OK)
        {
            fprintf(stderr, "stand-in case %zu: result %d phase %d status %d hint %d\n%s\n", k,
                    (int)prepared, (int)report.phase, (int)report.status,
                    (int)report.publishing_hint, cases[k].source);
        }
        CHECK(prepared == LITRYN_OK && report.phase == LITRYN_LIVE_READY &&
              report.status == LITRYN_OK);
        CHECK(equals_cold(s, &report) && equals_reference(s, &report));
        const size_t at = (size_t)(strstr(cases[k].source, cases[k].at) - cases[k].source);
        litryn_editor_problem out[8];
        const size_t count = litryn_editor_session_problems_from(s, 0, out, 8);
        bool listed = false;
        for (size_t i = 0; i < count; ++i)
        {
            listed |= out[i].code == cases[k].code && out[i].from <= at && at < out[i].to;
        }
        CHECK(listed);
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

/* Settled generated values (doc.page_count, doc.contents{page_numbers = true}) after edits that
 * change the page count and move a heading to another page: as a cold trusted session's, with
 * plans and pages kept and verified or not; a kept story never holds a stale count or number. */
/* A session with the test PNG supplied, trusted and prepared: its facts. */
static bool image_session_facts(const char *source, size_t length, litryn_editor_session **out,
                                litryn_vector *facts)
{
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 9, &policy, source,
                                                  length, NULL, 0, NULL, out) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(*out, "images/27f45f710ae1d156.png", test_png_bytes,
                                               sizeof(test_png_bytes)) == LITRYN_OK);
    litryn_editor_receipt receipt;
    const litryn_editor_command trust = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
    CHECK(litryn_editor_session_execute(*out, &trust, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(*out, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(litryn_editor_session_facts(*out, report.revision, report.publication, 16 * 1048576,
                                      facts) == LITRYN_OK);
    return true;
}

/* A `returns: visual` command drawing an image (doc.image, LANGUAGE §9) draws the supplied
 * file as the \image written in a group does; an edit of its call's input and an undo settle as a
 * cold session's, kept and verified or not. */
static bool generated_image_equal_cold(bool reuse)
{
#if LITRYN_NATIVE_RASTER
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char source[] =
        "\\command(photo, inputs: (w: 30mm), returns: visual){ return doc.image{file = "
        "'images/27f45f710ae1d156.png', x = 5 * mm, y = 5 * mm, width = w} }\n"
        "\\page(p, size: a6){\n  \\photo(w: 30mm)\n}\n"
        "\\paginate(t, size: a6){Text.}\n";
    static const char written[] =
        "\\page(p, size: a6){\n  \\group{\\image(\"images/27f45f710ae1d156.png\", width: 30mm, "
        "x: 5mm, y: 5mm)}\n}\n"
        "\\paginate(t, size: a6){Text.}\n";
    litryn_editor_session *s = NULL, *twin = NULL;
    litryn_vector a = {0}, b = {0};
    CHECK(image_session_facts(source, strlen(source), &s, &a));
    CHECK(image_session_facts(written, strlen(written), &twin, &b));
    CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
    litryn_vector_destroy(&a);
    litryn_vector_destroy(&b);
    litryn_editor_session_destroy(twin);
    litryn_u64 sequence = 1;
    litryn_editor_receipt receipt;
    const size_t at = (size_t)(strstr(source, "w: 30mm)\n}") - source);
    const litryn_editor_source_change change = {at, at + 7, "w: 42mm", 7};
    for (int step = 0; step < 2; ++step)
    {
        litryn_editor_command c = {.sequence = ++sequence,
                                   .revision = litryn_editor_session_state(s).revision,
                                   .kind = step ? LITRYN_EDITOR_UNDO : LITRYN_EDITOR_SOURCE_EDIT,
                                   .changes = step ? NULL : &change,
                                   .count = step ? 0 : 1};
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 16 * 1048576,
                                          &a) == LITRYN_OK);
        size_t length = 0;
        const char *now = (const char *)litryn_editor_session_bytes(s, &length);
        CHECK(image_session_facts(now, length, &twin, &b));
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        litryn_vector_destroy(&a);
        litryn_vector_destroy(&b);
        litryn_editor_session_destroy(twin);
    }
    litryn_editor_session_destroy(s);
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts(reuse ? "PASS a generated image draws its supplied file as written, kept and verified, "
                 "and settles as cold"
               : "PASS a generated image draws its supplied file as written and settles as cold");
#else
    (void)reuse;
#endif
    return true;
}

/* A visual Lua makes in text (LANGUAGE §5, §9): a shape in a line, in a heading and a
 * footnote, and a generated figure's drawn picture, each drawn by the graph read again once that
 * Lua has run (litryn_document_semantics_pictures). Untrusted, the text composes with each call's
 * needs-trust stand-in; granted, it settles as a cold session's after edits to a call's input, to
 * its Lua, to a value it names, to text beside it, a call typed anew and one removed, kept and
 * verified or not and under the worker's policy, then Undo restores the source. */
static bool lua_objects_equal_cold(int mode)
{
    const bool reuse = mode != 0;
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    static const char source[] =
        "\\let(rust: (r: 180, g: 80, b: 40))\n"
        "\\command(mark, inputs: (w: 3mm)){\n"
        "  return doc.content{'M ', doc.rectangle{width = w, height = 3 * mm, fill = 'rust'}}\n"
        "}\n"
        "\\command(plate, returns: blocks){\n"
        "  return doc.figure{doc.ellipse{width = 30 * mm, height = 12 * mm, fill = 'rust'}, "
        "doc.caption{body = 'Plate'}}\n"
        "}\n"
        "\\paginate(t, size: a6){\\heading{Head \\mark(w: 2mm) line}\n\n"
        "Lead \\mark(w: 4mm) tail\\footnote{Note \\mark(w: 2.5mm) end.}.\n\n"
        "\\plate\n\nAfter.}\n"
        "\\page(plate, width: 4in, height: 3in){\\rectangle(x: 5mm, y: 5mm, width: 10mm, height: "
        "3mm, fill: rust)}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    if (mode == 2)
    {
        policy.native = &worker;
    }
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy, source,
                                                  strlen(source), NULL, 0, NULL, &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);

    const struct
    {
        const char *from, *to;
    } edits[] = {
        {"mark(w: 4mm)", "mark(w: 6mm)"},          /* A call's input: a new picture. */
        {"mark(w: 2mm)", "mark(w: 5mm)"},          /* One in a heading. */
        {"Note ", "A note "},                      /* Text before one in a footnote. */
        {"width = 30 * mm", "width = 36 * mm"},    /* The figure's Lua. */
        {"height = 3 * mm", "height = 4 * mm"},    /* Every mark's Lua, the same inputs. */
        {"r: 180", "r: 90"},                       /* A value they name. */
        {"Lead ", "Lead and more "},               /* Text before one. */
        {"After.", "After \\mark(w: 4mm) again."}, /* A call typed anew. */
        {"\\mark(w: 6mm) ", ""},                   /* A call removed whole. */
        {"width: 10mm", "width: 20mm"},            /* A page's shape. */
    };

    for (size_t i = 0; i <= sizeof(edits) / sizeof(*edits); ++i)
    {
        if (i)
        {
            size_t length = 0;
            const char *now = (const char *)litryn_editor_session_bytes(s, &length);
            const char *at = strstr(now, edits[i - 1].from);
            CHECK(at != NULL);
            const size_t start = (size_t)(at - now);
            const litryn_editor_source_change change = {start, start + strlen(edits[i - 1].from),
                                                        edits[i - 1].to, strlen(edits[i - 1].to)};
            litryn_editor_command edit = {.sequence = ++sequence,
                                          .revision = litryn_editor_session_state(s).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            CHECK(litryn_editor_session_execute(s, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        if (!litryn_editor_session_authorized(s))
        {
            const litryn_editor_command trust = {.sequence = ++sequence,
                                                 .revision =
                                                     litryn_editor_session_state(s).revision,
                                                 .kind = LITRYN_EDITOR_TRUST};
            CHECK(litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(same_as_cold(s, true, &report));
    }
    /* Typed in the page's text, before the heading's call. */
    CHECK(type_at(s, 0, 0, "Big ", (size_t)++sequence));
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(same_as_cold(s, true, &report));
    for (size_t i = 0; i <= sizeof(edits) / sizeof(*edits); ++i)
    {
        const litryn_editor_command undo = {.sequence = ++sequence,
                                            .revision = litryn_editor_session_state(s).revision,
                                            .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
    }
    CHECK(bytes_are(s, source));
    if (!litryn_editor_session_authorized(s))
    {
        const litryn_editor_command trust = {.sequence = ++sequence,
                                             .revision = litryn_editor_session_state(s).revision,
                                             .kind = LITRYN_EDITOR_TRUST};
        CHECK(litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
    }
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(same_as_cold(s, true, &report));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts(mode == 2   ? "PASS visuals Lua makes in text, under the worker's policy, settle as cold "
                       "after edits"
         : mode == 1 ? "PASS visuals Lua makes in text, kept and verified, settle as cold after "
                       "edits"
                     : "PASS visuals Lua makes in text settle as cold after edits");
    return true;
}

/* The whole paint, with `from` in the source it holds, which travels as hex, read as `to`. */
static bool paint_reading(litryn_editor_session *s, const char *from, const char *to,
                          litryn_vector *out)
{
    litryn_live_snapshot shown;
    CHECK(litryn_editor_session_snapshot(s, &shown) == LITRYN_OK && snapshot_whole(&shown, out));
    char was[64], now[64];
    const size_t length = strlen(from), hex = 2 * length;
    CHECK(strlen(to) == length && hex < sizeof(was));
    for (size_t i = 0; i < length; ++i)
    {
        snprintf(was + 2 * i, 3, "%02x", (unsigned)(unsigned char)from[i]);
        snprintf(now + 2 * i, 3, "%02x", (unsigned)(unsigned char)to[i]);
    }
    unsigned char *bytes = out->data;
    for (size_t i = 0; i + hex <= out->length; ++i)
    {
        if (!memcmp(bytes + i, was, hex))
            memcpy(bytes + i, now, hex);
    }
    return true;
}

/* A page's frame without a height takes its text's, which is measured with everything the
 * document's Lua gives: an object's option beside it, an option in its text, a picture a call in
 * its text draws and an artwork's use a call makes. Before trust it is measured with the inch that
 * stands in for a value, as where that is written. Each different call an option needs runs once,
 * however many graphs measure the frames and the paginate's pages and settle its page numbers, and
 * not again for an edit elsewhere. */
static bool sized_frames_hold_lua(void)
{
    static const struct
    {
        const char *page;
        size_t calls;
        bool values; /* Its Lua gives values alone. */
    } cases[] = {
        {("\\rectangle(x: 0mm, y: 0mm, width: \\wide(n: 2), height: 3mm)"
          "\\frame(x: 5mm, y: 5mm, width: 60mm){Words of the frame.}"),
         1, true},
        {("\\frame(x: 5mm, y: 5mm, width: 60mm){\\block(start-indent: \\wide(n: 2)){Words of the "
          "frame.}}"),
         1, true},
        {"\\frame(x: 5mm, y: 5mm, width: 60mm){Words \\box of the frame.}", 1, false},
        {"\\frame(x: 5mm, y: 5mm, width: 60mm){Words \\dots of the \\box frame.}", 1, false},
        {("\\frame(x: 5mm, y: 5mm, width: \\wide(n: 9)){Words \\box of the frame.}"
          "\\frame(x: 5mm, y: 45mm, width: \\wide(n: 8)){\\block(start-indent: \\wide(n: 2)){Words "
          "of the frame.}}}\n"
          "\\paginate(s, width: 3in, height: 1in, margin: \\wide){Page \\page-number of "
          "\\page-count.\n\n\\block(start-indent: \\wide(n: 2)){More.}\n\nMore.\n\nMore.\n\nMore."),
         5, false},
    };

    static const char call[] = "\\wide(n: 2)", inch[] = "1in        ";
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    for (size_t i = 0; i < 2 * sizeof(cases) / sizeof(*cases); ++i)
    {
        const bool trusted = i & 1;
        char source[2048];
        const int length = snprintf(
            source, sizeof(source),
            "\\command(wide, inputs: (n: 1), returns: length){ return n * 5 * mm }\n"
            "\\command(box, returns: visual){\n"
            "  return doc.rectangle{width = 3 * mm, height = 9 * mm}\n}\n"
            "\\artwork(dot, inputs: (size: 1mm)){\\ellipse(x: 0mm, y: 0mm, width: size, height: "
            "size)}\n"
            "\\command(dots){ return doc.place{'dot', size = 7 * mm} }\n"
            "\\page(plate, width: 4in, height: 3in){%s}\n",
            cases[i / 2].page);
        CHECK(length > 0 && (size_t)length < sizeof(source));
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                      source, (size_t)length, NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        const litryn_editor_command trust = {.sequence = 1,
                                             .revision = litryn_editor_session_state(s).revision,
                                             .kind = LITRYN_EDITOR_TRUST};
        litryn_editor_receipt receipt;
        CHECK(!trusted || (litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK &&
                           receipt.status == LITRYN_OK));
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
        CHECK(report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(litryn_editor_session_state(s).lua_runs == (trusted ? cases[i / 2].calls : 0));
        if (trusted)
        {
            litryn_editor_problem told;
            CHECK(!litryn_editor_session_problems_from(s, 0, &told, 1));
            CHECK(same_as_cold(s, true, &report));
            CHECK(replace_in(s, "of the", "off the", 2, &report));
            CHECK(litryn_editor_session_state(s).lua_runs == cases[i / 2].calls);
            CHECK(same_as_cold(s, true, &report));
        }
        else if (cases[i / 2].values)
        {
            memcpy(strstr(source, call), inch, sizeof(inch) - 1);
            litryn_editor_session *written = NULL;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                          source, (size_t)length, NULL, 0, NULL,
                                                          &written) == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(written, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            litryn_vector shown, expected;
            CHECK(paint_reading(s, call, inch, &shown) &&
                  paint_reading(written, call, inch, &expected));
            CHECK(shown.length == expected.length &&
                  !memcmp(shown.data, expected.data, expected.length));
            litryn_vector_destroy(&shown);
            litryn_vector_destroy(&expected);
            litryn_editor_session_destroy(written);
        }
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    puts("PASS a page's frame takes its height from its text with what the document's Lua gives, "
         "each call run once");
    return true;
}

/* A value or a visual whose Lua fails, or gives something else, is one problem at its call wherever
 * the document writes that call, one given an option its command does not declare at that option;
 * everything beside it stands. */
static bool failing_values_stand_alone(void)
{
    static const struct
    {
        const char *lua, *options, *at;
        unsigned code;
    } values[] = {{"returns: length){ local t = nil return t.a }", "", "\\x", 3199},
                  {"returns: length){ return 'a' }", "", "\\x", 3037},
                  {"returns: length){ return 3 * mm }", "(nosuch: 1)", "nosuch", 3018}},
      visuals[] = {{"returns: visual){ local t = nil return t.a }", "", "\\x", 3199},
                   {"returns: visual){ return 'a' }", "", "\\x", 3270},
                   {"returns: visual){ return doc.rectangle{width = 3 * mm} }", "", "\\x", 3014},
                   {"returns: visual){ return doc.rectangle{width = 3 * mm, height = 3 * mm} }",
                    "(nosuch: 1)", "nosuch", 3018}};

    static const char *const valued[] = {
        "\\page(p){\\rectangle(x: 2mm, y: 2mm, width: \\x, height: 9mm)\\ellipse(x: 5mm, y: 2mm, "
        "width: 5mm, height: 9mm)}",
        "\\style(st, space-before: \\x)\n\\paginate(s){\\block(style: st){Text of it.}}",
        "\\let(v: \\x)\n\\paginate(s){Text of it.}",
        "\\paginate(s){\\block(start-indent: \\x){Text of it.}\n\nMore.}",
        "\\paginate(s){Text \\rectangle(width: \\x, height: 3mm) of it.\n\nMore.}",
        "\\paginate(s, columns: 2, gutter: \\x){Text of it.}",
        "\\story(t, through: [a]){Text of it.}\n"
        "\\page(p){\\frame(a, x: 2mm, y: 2mm, width: 60mm, height: \\x)}",
        "\\artwork(w){\\rectangle(x: 0mm, y: 0mm, width: \\x, height: 3mm)}\n"
        "\\page(p){\\w(x: 5mm, y: 5mm)}",
        "\\artwork(w, inputs: (n: 3mm)){\\rectangle(x: 0mm, y: 0mm, width: n, height: 3mm)}\n"
        "\\paginate(s){Text \\w(n: \\x) of it.}",
        "\\document(tab-stops: [\\x])\n\\paginate(s){Text of it.}",
    };
    static const char *const drawn[] = {
        "\\paginate(s){Text \\x of it.\n\nMore.}",
        "\\paginate(s){Text.\n\n\\x\n\nMore.}",
        "\\paginate(s){Text.\n\n\\figure{\\x\\caption{Cap}}\n\nMore.}",
        "\\paginate(s){Text \\group(width: 5mm, height: 5mm){\\x} of it.\n\nMore.}",
        "\\page(p){\\x\\rectangle(x: 9mm, y: 2mm, width: 5mm, height: 9mm)}",
        "\\page(p){\\group(x: 5mm, y: 5mm){\\x}\\ellipse(x: 9mm, y: 2mm, width: 5mm, height: 9mm)}",
        "\\artwork(w){\\x}\n\\page(p){\\w(x: 5mm, y: 5mm)}",
    };

    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    const size_t value_places = sizeof(valued) / sizeof(*valued);
    const size_t places = value_places + sizeof(drawn) / sizeof(*drawn);
    for (size_t i = 0; i < places; ++i)
    {
        const bool value = i < value_places;
        const size_t kinds =
            value ? sizeof(values) / sizeof(*values) : sizeof(visuals) / sizeof(*visuals);
        for (size_t k = 0; k < kinds; ++k)
        {
            char source[1024];
            const char *const place = value ? valued[i] : drawn[i - value_places];
            const size_t called = (size_t)(strstr(place, "\\x") - place) + strlen("\\x");
            const int length =
                snprintf(source, sizeof(source), "\\command(x, %s\n%.*s%s%s\n",
                         value ? values[k].lua : visuals[k].lua, (int)called, place,
                         value ? values[k].options : visuals[k].options, place + called);
            CHECK(length > 0 && (size_t)length < sizeof(source));
            test_allocator_state memory = {0};
            litryn_editor_session *s = NULL;
            litryn_live_policy policy = session_policy();
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                          source, (size_t)length, NULL, 0, NULL,
                                                          &s) == LITRYN_OK);
            const litryn_editor_command trust = {.sequence = 1,
                                                 .revision =
                                                     litryn_editor_session_state(s).revision,
                                                 .kind = LITRYN_EDITOR_TRUST};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
            const size_t at =
                (size_t)(strstr(source, value ? values[k].at : visuals[k].at) - source);
            if (!one_problem_says(s, &report, value ? values[k].code : visuals[k].code, at, ""))
            {
                fprintf(stderr, "in: %s", source);
                return false;
            }
            CHECK(same_as_cold(s, true, &report));
            litryn_editor_session_destroy(s);
            CHECK(!memory.live_count && !memory.metadata_error);
        }
    }
    puts("PASS a value or a visual whose Lua fails is one problem at its call wherever it stands");
    return true;
}

/* The session's document shown with its Lua trusted, consent given where the last commands left
 * Lua that has none. */
static bool trusted_shown(litryn_editor_session *s, litryn_u64 *sequence,
                          litryn_live_report *report)
{
    if (!litryn_editor_session_authorized(s))
    {
        const litryn_editor_command trust = {.sequence = ++*sequence,
                                             .revision = litryn_editor_session_state(s).revision,
                                             .kind = LITRYN_EDITOR_TRUST};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
    }
    CHECK(litryn_editor_session_prepare(s, report) == LITRYN_OK);
    return true;
}

/* A call whose Lua fails stands as its bytes in a session too, and settles as a cold session's
 * wherever its cause is edited: beside it, in the call, in its command's Lua, for all its calls at
 * once, in a page's text whose frame takes its height from it, and back by Undo. */
static bool failing_calls_equal_cold(int mode)
{
    const litryn_live_native_policy held = session_native;
    session_native = mode ? worker_policy(true) : held;
    static const char source[] =
        "\\command(show, inputs: (n: 1)){ return 'No ' .. n }\n"
        "\\command(box, inputs: (w: 3mm), returns: visual){\n"
        "  return doc.rectangle{width = w, height = 3 * mm}\n}\n"
        "\\paginate(t, size: a6){\\heading{Head \\show(n: 2) line}\n\n"
        "Lead \\show(n: 3) and \\show tail\\footnote{Note \\show(n: 4) end.}.\n\n"
        "A \\box here and \\box(w: 5mm) there.\n\nAfter.}\n"
        "\\story(own, through: [f]){Plate \\show(n: 5) and \\box.}\n"
        "\\page(plate, width: 4in, height: 3in){\\frame(f, x: 5mm, y: 5mm, width: 60mm)}\n";

    static const struct
    {
        const char *from, *to;
        size_t problems; /* After it, in the whole document. */
    } edits[] = {
        {"'No ' .. n", "'No ' .. n.x", 5}, /* The Lua of every call: each fails. */
        {"Lead ", "Lead and more ", 5},
        {" tail", " long tail", 5},
        {"\\show(n: 3) ", "", 4},
        {"n.x", "n", 0},
        {"show(n: 2)", "show(m: 2)", 1}, /* An input it has not. */
        {"Head ", "The head ", 1},
        {"show(m: 2)", "show(n: 2)", 0},
        {"width = w, height = 3 * mm", "width = w", 3}, /* What each \box draws is no shape. */
        {"A \\box", "Now a \\box", 3},
        {"box(w: 5mm)", "box(w: 6mm)", 3},
        {"width = w", "width = w, height = 2 * mm", 0},
        {"returns: visual", "returns: length", 3}, /* No call of it belongs in text. */
        {"returns: length", "returns: visual", 0},
    };

    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy, source,
                                                  strlen(source), NULL, 0, NULL, &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;
    litryn_live_report report;
    const size_t count = sizeof(edits) / sizeof(*edits);
    for (size_t i = 0; i <= count; ++i)
    {
        if (i)
        {
            size_t length = 0;
            const char *now = (const char *)litryn_editor_session_bytes(s, &length);
            const char *at = strstr(now, edits[i - 1].from);
            CHECK(at != NULL);
            const size_t start = (size_t)(at - now);
            const litryn_editor_source_change change = {start, start + strlen(edits[i - 1].from),
                                                        edits[i - 1].to, strlen(edits[i - 1].to)};
            const litryn_editor_command edit = {.sequence = ++sequence,
                                                .revision = litryn_editor_session_state(s).revision,
                                                .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                                .changes = &change,
                                                .count = 1};
            CHECK(litryn_editor_session_execute(s, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        CHECK(trusted_shown(s, &sequence, &report));
        litryn_editor_problem listed[16];
        const size_t told = litryn_editor_session_problems_from(s, 0, listed, 16);
        size_t problems = 0;
        for (size_t k = 0; k < told; ++k)
        {
            problems += listed[k].code < LITRYN_PUBLISHING_WARNING_BASE;
        }
        const size_t expected = i ? edits[i - 1].problems : 0;
        if (report.phase != LITRYN_LIVE_READY || report.status != LITRYN_OK || problems != expected)
        {
            fprintf(stderr, "failing calls, edit %zu: phase %d status %d, %zu problems of %zu\n", i,
                    (int)report.phase, (int)report.status, problems, expected);
            CHECK(false);
        }
        CHECK(same_as_cold(s, true, &report));
    }
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_editor_command undo = {.sequence = ++sequence,
                                            .revision = litryn_editor_session_state(s).revision,
                                            .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
    }
    CHECK(bytes_are(s, source));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native = held;
    puts(mode ? "PASS calls whose Lua fails, kept and verified, settle as cold after edits"
              : "PASS calls whose Lua fails settle as cold after edits");
    return true;
}

typedef struct told_call
{
    const char *call; /* As written, the first of its bytes in the source. */
    const char *words;
} told_call;

/* Whether the session lists, warnings aside, one problem at a limit of one call for each of `told`,
 * up to the first without a call, in the order of their places. */
static bool limits_told(const litryn_editor_session *s, const litryn_live_report *report,
                        const told_call *told, size_t room)
{
    size_t length = 0;
    const char *const source = (const char *)litryn_editor_session_bytes(s, &length);
    litryn_editor_problem listed[16];
    const size_t count = litryn_editor_session_problems_from(s, 0, listed, 16);
    size_t expected = 0, found = 0, problems = 0;
    for (size_t i = 0; i < count; ++i)
    {
        problems += listed[i].code < LITRYN_PUBLISHING_WARNING_BASE;
    }
    while (expected < room && told[expected].call)
    {
        const size_t at = (size_t)(strstr(source, told[expected].call) - source);
        for (size_t i = 0; i < count; ++i)
        {
            litryn_spelling note;
            read_note(s, &listed[i], &note);
            found += listed[i].code ==
                         LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_LUA_LIMIT &&
                     listed[i].from == at && strstr(note.bytes, told[expected].words);
            litryn_spelling_destroy(&note);
        }
        ++expected;
    }
    for (size_t i = 0; (found != expected || problems != expected) && i < count; ++i)
    {
        fprintf(stderr, "problem %zu at %zu: %.24s\n", listed[i].code, listed[i].from,
                source + listed[i].from);
    }
    return report->phase == LITRYN_LIVE_READY && report->status == LITRYN_OK && found == expected &&
           problems == expected;
}

/* The first call of a command that meets a limit of one call is told, and none of its command after
 * it is run (SCRIPTING "Limits of one call"): of what stands in text, in the options written there
 * and among the pictures drawn there each, wherever the edit that made or mended it is, as a cold
 * session has them. What an edit leaves as it was is not run again for it, the call that never
 * ends among it, also where the letter is typed beside it. */
static bool limits_equal_cold(int mode)
{
    const litryn_live_native_policy held = session_native;
    session_native = mode ? worker_policy(true) : held;
    static const char source[] =
        "\\command(turns, inputs: (n: 1)){ while n > 1 do end return 'turn ' .. n }\n"
        "\\command(breadth, inputs: (w: 2), returns: length){ while w > 5 do end return w * mm }\n"
        "\\command(box, inputs: (k: 1), returns: visual){\n"
        "  while k > 1 do end return doc.rectangle{width = 3 * mm, height = 3 * mm}\n}\n"
        "\\paginate(t, size: a6){Lead \\turns and \\turns(n: 2), then \\turns(n: 3) and "
        "\\turns.\n\n"
        "A \\format(font-size: \\breadth(w: 3)){small} line.\n\n"
        "\\turns beside \\box and \\box(k: 2) and \\box.\n\n"
        "After \\format(font-size: \\breadth(w: 4)){larger} words.}\n";
    static const char steps[] = "Its Lua ran for more steps than a call may take";

    static const struct
    {
        const char *from, *to;
        told_call told[3];
        size_t calls; /* Of commands that return text, run for it where the last are kept. */
    } edits[] = {
        {"", "", {{"\\turns(n: 2)", steps}, {"\\box(k: 2)", ""}}, 2},
        {"Lead ", "Lead more ", {{"\\turns(n: 2)", steps}, {"\\box(k: 2)", ""}}, 1},
        {" words", " more words", {{"\\turns(n: 2)", steps}, {"\\box(k: 2)", ""}}, 0},
        {"beside", "right beside", {{"\\turns(n: 2)", steps}, {"\\box(k: 2)", ""}}, 0},
        /* Another call is the first to meet it, or none is: its paragraph's, then all there are. */
        {"turns(n: 2)", "turns(n: 1)", {{"\\turns(n: 3)", steps}, {"\\box(k: 2)", ""}}, 3 + 3},
        {"turns(n: 3)", "turns(n: 1)", {{"\\box(k: 2)", ""}}, 4 + 5},
        {"Lead ", "Lead \\turns(n: 4) ", {{"\\turns(n: 4)", steps}, {"\\box(k: 2)", ""}}, 1 + 1},
        {"breadth(w: 3)",
         "breadth(w: 6)",
         {{"\\turns(n: 4)", steps}, {"\\breadth(w: 6)", ""}, {"\\box(k: 2)", ""}},
         0},
        {"box(k: 2)", "box(k: 1)", {{"\\turns(n: 4)", steps}, {"\\breadth(w: 6)", ""}}, 0},
        {"\\turns(n: 4) ", "", {{"\\breadth(w: 6)", ""}}, 4 + 5},
        {"breadth(w: 6)", "breadth(w: 3)", {{NULL, NULL}}, 0},
        {"Lead ", "Lead \\box(k: 3) ", {{"\\box(k: 3)", ""}}, 4},
        {"while k > 1", "while k > 3", {{NULL, NULL}}, 5},
    };

    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy, source,
                                                  strlen(source), NULL, 0, NULL, &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;
    litryn_live_report report;
    const size_t count = sizeof(edits) / sizeof(*edits);
    for (size_t i = 0; i < count; ++i)
    {
        size_t length = 0;
        const char *const now = (const char *)litryn_editor_session_bytes(s, &length);
        const char *const at = strstr(now, edits[i].from);
        CHECK(at != NULL);
        const size_t start = (size_t)(at - now);
        const litryn_editor_source_change change = {start, start + strlen(edits[i].from),
                                                    edits[i].to, strlen(edits[i].to)};
        const litryn_editor_command edit = {.sequence = ++sequence,
                                            .revision = litryn_editor_session_state(s).revision,
                                            .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                            .changes = &change,
                                            .count = 1};
        CHECK(!i || (litryn_editor_session_execute(s, &edit, &receipt) == LITRYN_OK &&
                     receipt.status == LITRYN_OK));
        CHECK(trusted_shown(s, &sequence, &report));
        const size_t calls = litryn_document_semantics_calls(s->live->composed);
        if (!limits_told(s, &report, edits[i].told, 3) || (mode && calls != edits[i].calls))
        {
            fprintf(stderr, "limits, edit %zu: phase %d status %d, %zu calls of %zu\n", i,
                    (int)report.phase, (int)report.status, calls, edits[i].calls);
            CHECK(false);
        }
        CHECK(same_as_cold(s, true, &report));
    }
    for (size_t i = 1; i < count; ++i)
    {
        const litryn_editor_command undo = {.sequence = ++sequence,
                                            .revision = litryn_editor_session_state(s).revision,
                                            .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
    }
    CHECK(bytes_are(s, source) && trusted_shown(s, &sequence, &report) &&
          limits_told(s, &report, edits[0].told, 3) && same_as_cold(s, true, &report));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native = held;
    puts(mode ? "PASS calls at a limit, kept and verified, settle as cold after edits"
              : "PASS calls at a limit settle as cold after edits");
    return true;
}

/* What a call makes behind a picture's call in its words is numbered and found whether that picture
 * is drawn or stands as its bytes. A call spelled alike decides it, which an edit puts before the
 * first to meet a limit, takes out or puts behind it. So it is behind endnotes a call collects. */
static bool drawn_elsewhere_equals_cold(int mode)
{
    const litryn_live_native_policy held = session_native;
    session_native = mode ? worker_policy(true) : held;
    static const char source[] =
        "\\command(box, inputs: (k: 0), returns: visual){\n"
        "  while k > 1 do end return doc.rectangle{width = 3 * mm, height = 2 * mm}\n}\n"
        "\\command(steps, returns: blocks){ return doc.content{\n"
        "  doc.heading{level = 2, numbering = 'arabic', body = 'Steps'}, doc.list{kind =\n"
        "  'numbered', body = {doc.item{body = 'One'}, doc.item{body = 'Two'}}}} }\n"
        "\\command(aside, takes: blocks, returns: blocks){ return doc.forward(body) }\n"
        "\\command(back, returns: blocks){ return doc.content{doc.endnotes(),\n"
        "  doc.heading{level = 2, numbering = 'arabic', body = 'After'}} }\n"
        "\\paginate(t, size: a6){One two.\n\n\\box(k: 2) stands.\n\n"
        "\\aside{The \\box(k: 1)\n\n\\steps()\n}\n\n"
        "Words\\endnote{A \\box(k: 1) in a note.}.\n\n\\back()\n\nLast.}\n";

    static const struct
    {
        const char *from, *to;
    } edits[] = {{"", ""},
                 {"One two", "One \\box(k: 1) two"},
                 {"Last", "The last"},
                 {"One \\box(k: 1) two", "One two"},
                 {"The last", "The \\box(k: 1) last"},
                 {"k: 2", "k: 0"}};

    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1, &policy, source,
                                                  strlen(source), NULL, 0, NULL, &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        size_t length = 0;
        const char *const now = (const char *)litryn_editor_session_bytes(s, &length);
        const char *const at = strstr(now, edits[i].from);
        CHECK(at != NULL);
        const size_t start = (size_t)(at - now);
        const litryn_editor_source_change change = {start, start + strlen(edits[i].from),
                                                    edits[i].to, strlen(edits[i].to)};
        const litryn_editor_command edit = {.sequence = ++sequence,
                                            .revision = litryn_editor_session_state(s).revision,
                                            .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                            .changes = &change,
                                            .count = 1};
        litryn_editor_receipt receipt;
        litryn_live_report report;
        CHECK(!i || (litryn_editor_session_execute(s, &edit, &receipt) == LITRYN_OK &&
                     receipt.status == LITRYN_OK));
        CHECK(trusted_shown(s, &sequence, &report));
        if (report.phase != LITRYN_LIVE_READY || report.status != LITRYN_OK)
        {
            fprintf(stderr, "a picture drawn elsewhere, edit %zu: phase %d status %d\n", i,
                    (int)report.phase, (int)report.status);
        }
        CHECK(report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
              same_as_cold(s, true, &report));
    }
    litryn_editor_session_destroy(s);
    session_native = held;
    puts(mode ? "PASS what a call makes behind a picture, kept and verified, is found drawn or not"
              : "PASS what a call makes behind a picture is found whether it is drawn or not");
    return true;
}

/* A generated figure's image no authored \image names (LANGUAGE §9) is found once its Lua has
 * run: Dependencies lists it unresolved, Supply resolves it, it is read by the document, and the
 * figure equals the written one, before and after an edit of its Lua and an undo, kept and
 * verified or not. */
static bool lua_figure_file_equal_cold(bool reuse)
{
#if LITRYN_NATIVE_RASTER
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char source[] =
        "\\command(plate, returns: blocks){ return doc.figure{doc.image{file = "
        "'images/27f45f710ae1d156.png', width = 30 * mm}, doc.caption{body = 'Plate'}} }\n"
        "\\paginate(t, size: a6){Before.\n\n\\plate\n\nAfter.}\n";
    static const char written[] =
        "\\paginate(t, size: a6){Before.\n\n\\figure{\\image(\"images/27f45f710ae1d156.png\", "
        "width: 30mm)\\caption{Plate}}\n\nAfter.}\n";
    litryn_live_policy policy = session_policy();
    litryn_editor_session *s = NULL, *twin = NULL;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 9, &policy, source,
                                                  strlen(source), NULL, 0, NULL, &s) == LITRYN_OK);
    litryn_editor_receipt receipt;
    const litryn_editor_command trust = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
    CHECK(litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    litryn_live_report report;
    /* Missing where the call stands, which alone names it and stands there as its bytes. */
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          one_problem_says(
              s, &report, LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_FILE_MISSING,
              (size_t)(strstr(source, "\\plate\n") - source), ""));
    litryn_vector json = {0};
    CHECK(litryn_editor_session_library_state(s, litryn_editor_session_state(s).revision, true,
                                              1024 * 1024, &json) == LITRYN_OK &&
          litryn_vector_append(&json, "", 1) == LITRYN_OK);
    CHECK(strstr(json.data, "\"unresolved\":[{\"path\":\"images/27f45f710ae1d156.png\","
                            "\"status\":\"missing\"}]"));
    litryn_vector_destroy(&json);
    CHECK(litryn_editor_session_library_supply(s, "images/27f45f710ae1d156.png", test_png_bytes,
                                               sizeof(test_png_bytes)) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    json = (litryn_vector){0};
    CHECK(litryn_editor_session_library_state(s, litryn_editor_session_state(s).revision, true,
                                              1024 * 1024, &json) == LITRYN_OK &&
          litryn_vector_append(&json, "", 1) == LITRYN_OK);
    const char *listed = strstr(json.data, "{\"path\":\"images/27f45f710ae1d156.png\"");
    /* Read by the document: its own entry says so, before any other file's. */
    const char *used = listed ? strstr(listed, "\"used\":") : NULL;
    CHECK(used && !strncmp(used, "\"used\":true", 11) && !strstr(json.data, "\"unresolved\""));
    litryn_vector_destroy(&json);
    litryn_vector a = {0}, b = {0};
    CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 16 * 1048576, &a) ==
          LITRYN_OK);
    CHECK(image_session_facts(written, strlen(written), &twin, &b));
    CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
    litryn_vector_destroy(&a);
    litryn_vector_destroy(&b);
    litryn_editor_session_destroy(twin);
    litryn_u64 sequence = 1;
    const size_t at = (size_t)(strstr(source, "width = 30") - source);
    const litryn_editor_source_change change = {at, at + 10, "width = 42", 10};
    for (int step = 0; step < 2; ++step)
    {
        litryn_editor_command c = {.sequence = ++sequence,
                                   .revision = litryn_editor_session_state(s).revision,
                                   .kind = step ? LITRYN_EDITOR_UNDO : LITRYN_EDITOR_SOURCE_EDIT,
                                   .changes = step ? NULL : &change,
                                   .count = step ? 0 : 1};
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        if (!litryn_editor_session_authorized(s))
        {
            const litryn_editor_command again = {.sequence = ++sequence,
                                                 .revision =
                                                     litryn_editor_session_state(s).revision,
                                                 .kind = LITRYN_EDITOR_TRUST};
            CHECK(litryn_editor_session_execute(s, &again, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 16 * 1048576,
                                          &a) == LITRYN_OK);
        static const char wider[] =
            "\\paginate(t, size: a6){Before.\n\n\\figure{\\image(\"images/27f45f710ae1d156.png\", "
            "width: 42mm)\\caption{Plate}}\n\nAfter.}\n";
        const char *twin_source = step ? written : wider;
        CHECK(image_session_facts(twin_source, strlen(twin_source), &twin, &b));
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        litryn_vector_destroy(&a);
        litryn_vector_destroy(&b);
        litryn_editor_session_destroy(twin);
    }
    litryn_editor_session_destroy(s);
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts(reuse ? "PASS a figure's image only Lua names is listed, supplied and drawn as written, "
                 "kept and verified"
               : "PASS a figure's image only Lua names is listed, supplied and drawn as written");
#else
    (void)reuse;
#endif
    return true;
}

/* A `returns: visual` command's call in text and as a figure's picture (LANGUAGE §5, §8, §9)
 * is drawn as an unnamed artwork holding its visual: untrusted it stands as nothing in its line
 * with warning 4010 at each call; granted, it settles as a cold session's after edits to a call's
 * input, to its Lua with the same inputs, to text beside it and a call typed anew, in a paragraph,
 * a heading and a footnote, kept and verified or not, then Undo restores the source. */
/* What is left out of a document is nodes of its own: a picture a call made, read as a spelling
 * with nodes of its own, keeps every option, in text and in a figure, beside text at the root. */
static bool made_pictures_keep_their_options(void)
{
    static const char stray[] =
        "Stray \\strong{words} \\emph{at} the \\strike{very} \\strong{root} "
        "\\emph{of} the file.\n";
    static const char text[] =
        "\\let(rust: (r: 180, g: 80, b: 40))\n"
        "\\command(dot){ return doc.rectangle{width = 4 * mm, height = 3 * mm, fill = 'rust'} }\n"
        "\\command(plate, returns: blocks){ return doc.figure{body = {doc.group{width = 30 * mm, "
        "height = 12 * mm, body = doc.rectangle{width = 20 * mm, height = 10 * mm, "
        "fill = 'rust'}}, doc.caption{body = 'Plate'}}} }\n"
        "\\paginate(t, size: a6){Lead \\dot tail.\n\n\\plate}\n\n";
    size_t drawn[2] = {0};
    for (size_t k = 0; k < 2; ++k)
    {
        char whole[1024];
        const int n = snprintf(whole, sizeof(whole), "%s%s", text, k ? stray : "");
        CHECK(n > 0 && (size_t)n < sizeof(whole));
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                      whole, (size_t)n, NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        const litryn_editor_command trust = {
            .sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
        litryn_editor_receipt receipt;
        litryn_live_report report;
        CHECK(litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_editor_problem problems[4];
        CHECK(litryn_editor_session_problems_from(s, 0, problems, 4) == k &&
              (!k || (problems[0].code == 3005 && problems[0].from == sizeof(text) - 1)));
        litryn_live_snapshot paint;
        CHECK(litryn_editor_session_snapshot(s, &paint) == LITRYN_OK);
        drawn[k] = snapshot_count(&paint, "b45028");
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    CHECK(drawn[0] && drawn[1] == drawn[0]);
    puts("PASS a picture a call made keeps its options beside what the document leaves out");
    return true;
}

/* mode 0: cold; 1: reused and verified; 2: the worker's policy (sections, glyph runs and
 * publication reuse verified), where trust changes a call's size with no source byte changed. */
static bool visual_calls_in_text_equal_cold(int mode)
{
    const bool reuse = mode != 0;
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    static const char source[] =
        "\\let(rust: (r: 180, g: 80, b: 40))\n"
        "\\command(badge, inputs: (w: 3mm), returns: visual){\n"
        "  return doc.rectangle{width = w, height = 3 * mm, fill = 'rust'}\n"
        "}\n"
        "\\paginate(t, size: a6){\\heading{Head \\badge(w: 2mm) line}\n\n"
        "Lead \\badge(w: 4mm) tail\\footnote{Note \\badge(w: 2.5mm) mark.}.\n\n"
        "\\figure{\\badge(w: 30mm) \\caption{Plate}}\n\nAfter.}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    if (mode == 2)
    {
        policy.native = &worker;
    }
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy, source,
                                                  strlen(source), NULL, 0, NULL, &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;
    litryn_live_report report;
    /* Untrusted, no Lua runs: each call draws nothing, with warning 4010 at it. */
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    {
        litryn_editor_problem problems[8];
        const size_t count = litryn_editor_session_problems_from(s, 0, problems, 8);
        static const char *const calls[] = {"\\badge(w: 2mm)", "\\badge(w: 4mm)",
                                            "\\badge(w: 2.5mm)", "\\badge(w: 30mm)"};
        CHECK(count == 4);
        for (size_t k = 0; k < count; ++k)
        {
            CHECK(problems[k].code == 4010 &&
                  problems[k].from == (size_t)(strstr(source, calls[k]) - source));
        }
        litryn_live_snapshot paint;
        CHECK(litryn_editor_session_snapshot(s, &paint) == LITRYN_OK);
        CHECK(snapshot_count(&paint, "5028") == 0);
    }

    const struct
    {
        const char *from, *to;
    } edits[] = {
        {"badge(w: 4mm)", "badge(w: 6mm)"},         /* A call's input. */
        {"badge(w: 2mm)", "badge(w: 5mm)"},         /* One in a heading. */
        {"Head ", "Head and "},                     /* Text before it there. */
        {"Note ", "A note "},                       /* Text before one in a footnote. */
        {"badge(w: 2.5mm)", "badge(w: 1mm)"},       /* Its input. */
        {"height = 3 * mm", "height = 5 * mm"},     /* Its Lua, the same inputs. */
        {"Lead ", "Lead and more "},                /* Text before it. */
        {"After.", "After \\badge(w: 4mm) again."}, /* A call typed anew. */
        {"\\badge(w: 6mm) ", ""},                   /* A call removed whole. */
    };

    for (size_t i = 0; i <= sizeof(edits) / sizeof(*edits); ++i)
    {
        if (i)
        {
            size_t length = 0;
            const char *now = (const char *)litryn_editor_session_bytes(s, &length);
            const char *at = strstr(now, edits[i - 1].from);
            CHECK(at != NULL);
            const size_t start = (size_t)(at - now);
            const litryn_editor_source_change change = {start, start + strlen(edits[i - 1].from),
                                                        edits[i - 1].to, strlen(edits[i - 1].to)};
            litryn_editor_command edit = {.sequence = ++sequence,
                                          .revision = litryn_editor_session_state(s).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            CHECK(litryn_editor_session_execute(s, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        if (!litryn_editor_session_authorized(s))
        {
            const litryn_editor_command trust = {.sequence = ++sequence,
                                                 .revision =
                                                     litryn_editor_session_state(s).revision,
                                                 .kind = LITRYN_EDITOR_TRUST};
            CHECK(litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(same_as_cold(s, true, &report));
        /* Drawn, not a stand-in: the paint holds the rust colour. */
        litryn_live_snapshot paint;
        CHECK(litryn_editor_session_snapshot(s, &paint) == LITRYN_OK);
        const size_t drawn = snapshot_count(&paint, "5028");
        CHECK(drawn && drawn != SIZE_MAX);
    }
    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        const litryn_editor_command undo = {.sequence = ++sequence,
                                            .revision = litryn_editor_session_state(s).revision,
                                            .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
    }
    CHECK(bytes_are(s, source));
    if (!litryn_editor_session_authorized(s))
    {
        const litryn_editor_command trust = {.sequence = ++sequence,
                                             .revision = litryn_editor_session_state(s).revision,
                                             .kind = LITRYN_EDITOR_TRUST};
        CHECK(litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
    }
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(same_as_cold(s, true, &report));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts(mode == 2   ? "PASS a visual call in text and as a figure's picture, under the worker's "
                       "policy, settles as cold after edits"
         : mode == 1 ? "PASS a visual call in text and as a figure's picture, kept and verified, "
                       "settles as cold after edits"
                     : "PASS a visual call in text and as a figure's picture settles as cold after "
                       "edits");
    return true;
}

/* A library's `returns: visual` command placing a document's artwork (`doc.place{'chart'}`,
 * LANGUAGE §9) draws it as `\chart(x:, y:, tint: rust)` written at the call: after edits to
 * the artwork, a value its input names, the call's place among the page's children and an undo, the
 * trusted session's facts equal a cold trusted session's of the same bytes and library, kept and
 * verified or not. */
static bool library_visual_places_artwork(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char library[] = "\\command(mark, returns: visual){ return doc.place{'chart', x = "
                                  "12 * mm, y = 10 * mm, tint "
                                  "= 'rust'} }\n";
    static const char path[] = "styles/marks.litryn";
    static const char source[] =
        "\\use(m, file: \"styles/marks.litryn\")\n"
        "\\let(rust: (r: 180, g: 80, b: 40))\n"
        "\\artwork(chart, inputs: (tint: color)){\\rectangle(width: 10mm, height: 6mm, fill: "
        "tint)}\n"
        "\\page(p, size: a6){\n  \\m.mark\n  \\rectangle(x: 5mm, y: 60mm, width: 5mm, height: 5mm, "
        "fill: (r: 0, g: 0, b: 0))\n}\n"
        "\\paginate(t, size: a6){Text.}\n";
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2, &policy, source,
                                                  strlen(source), NULL, 0, NULL, &s) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(s, path, library, sizeof(library) - 1) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;
    litryn_live_report report;

    const struct
    {
        const char *from, *to;
    } edits[] = {
        {"width: 10mm, height: 6mm", "width: 14mm, height: 6mm"}, /* The artwork it places. */
        {"r: 180,", "r: 20,"}, /* A value the use's input names. */
        {"  \\m.mark\n  \\rectangle(x: 5mm, y: 60mm, width: 5mm, height: 5mm, fill: (r: 0, g: 0, "
         "b: 0))\n",
         "  \\rectangle(x: 5mm, y: 60mm, width: 5mm, height: 5mm, fill: (r: 0, g: 0, b: 0))\n  "
         "\\m.mark\n"}, /* Its place in paint order. */
    };

    const size_t count = sizeof(edits) / sizeof(*edits);
    for (size_t i = 0; i <= count + 1; ++i)
    {
        if (i && i <= count)
        {
            size_t length = 0;
            const char *now = (const char *)litryn_editor_session_bytes(s, &length);
            const char *at = strstr(now, edits[i - 1].from);
            CHECK(at != NULL);
            const size_t start = (size_t)(at - now);
            const litryn_editor_source_change change = {start, start + strlen(edits[i - 1].from),
                                                        edits[i - 1].to, strlen(edits[i - 1].to)};
            litryn_editor_command edit = {.sequence = ++sequence,
                                          .revision = litryn_editor_session_state(s).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            CHECK(litryn_editor_session_execute(s, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        else if (i)
        {
            const litryn_editor_command undo = {.sequence = ++sequence,
                                                .revision = litryn_editor_session_state(s).revision,
                                                .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        if (!litryn_editor_session_authorized(s))
        {
            const litryn_editor_command trust = {.sequence = ++sequence,
                                                 .revision =
                                                     litryn_editor_session_state(s).revision,
                                                 .kind = LITRYN_EDITOR_TRUST};
            CHECK(litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        /* A cold trusted session of the same bytes and library. */
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
        litryn_editor_session *cold = NULL;
        litryn_live_report cold_report;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 9, &policy,
                                                      (const char *)bytes, length, NULL, 0, NULL,
                                                      &cold) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(cold, path, library, sizeof(library) - 1) ==
              LITRYN_OK);
        const litryn_editor_command trust = {.sequence = 1,
                                             .revision = litryn_editor_session_state(cold).revision,
                                             .kind = LITRYN_EDITOR_TRUST};
        CHECK(litryn_editor_session_execute(cold, &trust, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(cold, &cold_report) == LITRYN_OK &&
              cold_report.phase == LITRYN_LIVE_READY && cold_report.status == LITRYN_OK);
        litryn_vector warm = {0}, expected = {0};
        CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 16 * 1024 * 1024,
                                          &warm) == LITRYN_OK &&
              litryn_editor_session_facts(cold, cold_report.revision, cold_report.publication,
                                          16 * 1024 * 1024, &expected) == LITRYN_OK);
        CHECK(warm.length == expected.length && !memcmp(warm.data, expected.data, warm.length));
        /* Drawn: the paint holds the artwork's colour, rust or (edited) its new red. */
        litryn_live_snapshot paint;
        CHECK(litryn_editor_session_snapshot(s, &paint) == LITRYN_OK);
        const char *colour = i >= 2 ? "145028" : "b45028";
        const size_t drawn = snapshot_count(&paint, colour);
        CHECK(drawn && drawn != SIZE_MAX);
        litryn_vector_destroy(&warm);
        litryn_vector_destroy(&expected);
        litryn_editor_session_destroy(cold);
    }
    litryn_editor_session_destroy(s);
    printf("PASS a library's visual placing a document artwork follows the artwork, its value, "
           "its place and an undo, equal to cold trusted%s\n",
           reuse ? ", kept and verified" : "");
    return true;
}

static bool lua_picture_query(test_allocator_state *memory, const char *source,
                              litryn_editor_session **out, litryn_vector facts[2],
                              litryn_vector pdf[2])
{
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), 1, &policy, source,
                                                  strlen(source), NULL, 0, NULL, out) == LITRYN_OK);
    litryn_editor_session *s = *out;
    litryn_editor_receipt receipt;
    /* Opened, shown untrusted, then trusted, as the editor does. */
    litryn_live_report untrusted;
    CHECK(litryn_editor_session_prepare(s, &untrusted) == LITRYN_OK &&
          untrusted.phase == LITRYN_LIVE_READY);
    const litryn_editor_command trust = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
    CHECK(litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK);
    const size_t text = (size_t)(strstr(source, "Text.") - source) + 4;
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(same_as_cold(s, true, &report));
        CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 16 * 1024 * 1024,
                                          &facts[k]) == LITRYN_OK);
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 << 20, false, &pdf[k]) == LITRYN_OK);
        /* Then one word typed in the page's text: the edited revision's queries draw them too. */
        const litryn_editor_source_change change = {text, text, " more", 5};
        const litryn_editor_command edit = {.sequence = 2,
                                            .revision = litryn_editor_session_state(s).revision,
                                            .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                            .changes = &change,
                                            .count = 1};
        CHECK(k || (litryn_editor_session_execute(s, &edit, &receipt) == LITRYN_OK &&
                    receipt.status == LITRYN_OK));
    }
    return true;
}

static bool lua_pictures_in_queries(int mode)
{
    const litryn_live_native_policy held = session_native;
    if (mode == 2)
    {
        session_native = worker_policy(false);
    }
    else
    {
        session_native.reuse_plans = mode == 1;
        session_native.verify_pages = mode == 1;
    }
#define PICTURE_HEAD \
    "\\artwork(chart, inputs: (legend: string)){\\rectangle(width: 40pt, height: 20pt, fill: " \
    "black) \\frame(x: 50pt, y: 0pt, width: 90pt, height: 12pt){\\block(font-size: 7pt, " \
    "leading: 8pt){\\legend}}}\n"
    static const char made[] = PICTURE_HEAD
        "\\command(fig, inputs: (count: \"2 notes\"), subject: count, returns: blocks){\n"
        "  return doc.figure({body = {doc.group({width = 2 * inch, height = 0.5 * "
        "inch, alt = 'A', body = doc.place({'chart', legend = doc.text(count)})}), "
        "doc.caption({body = doc.text('Cap')})}})\n"
        "}\n"
        "\\paginate(r, width: 4in, height: 6in){\nText.\n\n\\fig(\"2 notes\")\n\n"
        "\\figure{\\group(width: 2in, height: 0.5in, alt: \"A\"){\\chart(legend: \"3 notes\")}"
        "\\caption{Cap}}\n\n\\fig(\"1 note\")\n}\n";
    static const char written[] =
        PICTURE_HEAD "\\paginate(r, width: 4in, height: 6in){\nText.\n\n\\figure{\\group(width: "
                     "2in, height: 0.5in, alt: \"A\"){\\chart(legend: \"2 notes\")}\\caption{Cap}}"
                     "\n\n\\figure{\\group(width: 2in, height: 0.5in, alt: \"A\"){\\chart(legend: "
                     "\"3 notes\")}\\caption{Cap}}\n\n\\figure{\\group(width: 2in, height: 0.5in, "
                     "alt: \"A\"){\\chart(legend: \"1 note\")}\\caption{Cap}}\n}\n";
#undef PICTURE_HEAD
    /* One allocator each: both sessions stay open while their outputs are compared. */
    static test_allocator_state memory[2];
    memset(memory, 0, sizeof(memory));
    litryn_editor_session *sessions[2] = {NULL, NULL};
    litryn_vector facts[2][2] = {{{0}}}, pdf[2][2] = {{{0}}};
    bool passed = lua_picture_query(&memory[0], made, &sessions[0], facts[0], pdf[0]) &&
                  lua_picture_query(&memory[1], written, &sessions[1], facts[1], pdf[1]);
    for (size_t k = 0; k < 2; ++k)
    {
        passed = passed && facts[0][k].length && facts[1][k].length &&
                 pdf[0][k].length == pdf[1][k].length &&
                 !memcmp(pdf[0][k].data, pdf[1][k].data, pdf[0][k].length);
    }
    for (size_t k = 0; k < 4; ++k)
    {
        litryn_vector_destroy(&facts[k / 2][k % 2]);
        litryn_vector_destroy(&pdf[k / 2][k % 2]);
    }
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_editor_session_destroy(sessions[k]);
    }
    session_native = held;
    CHECK(passed);
    CHECK(!memory[0].live_count && !memory[0].metadata_error && !memory[1].live_count &&
          !memory[1].metadata_error);
    printf("PASS Lua-made pictures with a text frame, two instances of one artwork, and a written "
           "one between them: facts and the PDF proof as written, before and after an edit%s\n",
           mode == 2   ? ", under the worker's policy"
           : mode == 1 ? ", kept and verified"
                       : "");
    return true;
}

/* A `returns: visual` command's drawing settles as a cold session's (LANGUAGE §9) after edits
 * to its call's inputs, to a value its visual names, to its Lua with the same inputs (granted
 * again) and to an undo, kept and verified or not; and no edit names a node it drew: a shape
 * update, a paint, a box edit, a deletion and a move of each are refused, Source unchanged. */
static bool generated_visuals_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char source[] =
        "\\let(rust: (r: 180, g: 80, b: 40))\n"
        "\\command(badges, inputs: (n: 2), returns: visual){\n"
        "  local k = {}\n"
        "  for i = 1, n do k[i] = doc.rectangle{x = i * 12 * mm, y = 10 * mm, width = 10 * mm, "
        "height = 10 * mm, fill = 'rust'} end\n"
        "  return doc.group{body = k}\n"
        "}\n"
        "\\command(marks, returns: visual){\n"
        "  return doc.group{y = 30 * mm, body = {\n"
        "    doc.path{x = 5 * mm, y = 0 * mm, fill = 'rust', body = {doc.move{x = 0 * mm, y = 0 * "
        "mm}, doc.to{x = 20 * mm, y = 0 * mm, via = {x = 10 * mm, y = 9 * mm}}, doc.close()}},\n"
        "    doc.union{fill = 'rust', body = {doc.rectangle{x = 30 * mm, y = 0 * mm, width = 8 * "
        "mm, height = 8 * mm}, doc.ellipse{x = 34 * mm, y = 4 * mm, width = 8 * mm, height = 8 * "
        "mm}}},\n"
        "    doc.line{x = 50 * mm, y = 0 * mm, to = {x = 10 * mm, y = 10 * mm}, stroke = {paint = "
        "'rust', width = 2 * pt}}}}\n"
        "}\n"
        "\\page(p, size: a6){\n"
        "  \\badges(n: 2)\n"
        "  \\marks()\n"
        "  \\rectangle(x: 5mm, y: 60mm, width: 5mm, height: 5mm, fill: (r: 0, g: 0, b: 0))\n"
        "}\n"
        "\\paginate(t, size: a6){Text.}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy, source,
                                                  strlen(source), NULL, 0, NULL, &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;
    litryn_live_report report;

    const struct
    {
        const char *from, *to;
    } edits[] = {
        {"badges(n: 2)", "badges(n: 3)"},               /* The call's input. */
        {"r: 180,", "r: 20,"},                          /* A value the visual names. */
        {"height = 10 * mm", "height = 14 * mm"},       /* Its Lua, the same inputs. */
        {"y: 60mm, width: 5mm", "y: 61mm, width: 5mm"}, /* The page's own rectangle. */
        {"y = 9 * mm}", "y = 12 * mm}"},                /* A path's curve. */
    };

    for (size_t i = 0; i <= sizeof(edits) / sizeof(*edits); ++i)
    {
        if (i)
        {
            size_t length = 0;
            const char *now = (const char *)litryn_editor_session_bytes(s, &length);
            const char *at = strstr(now, edits[i - 1].from);
            CHECK(at != NULL);
            const size_t start = (size_t)(at - now);
            const litryn_editor_source_change change = {start, start + strlen(edits[i - 1].from),
                                                        edits[i - 1].to, strlen(edits[i - 1].to)};
            litryn_editor_command edit = {.sequence = ++sequence,
                                          .revision = litryn_editor_session_state(s).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            CHECK(litryn_editor_session_execute(s, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        if (!i)
        {
            /* Untrusted, no Lua runs: each call draws nothing, with warning 4010 at it. */
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            litryn_editor_problem problems[8];
            const size_t count = litryn_editor_session_problems_from(s, 0, problems, 8);
            const size_t badges = (size_t)(strstr(source, "\\badges(n: 2)") - source),
                         marks = (size_t)(strstr(source, "\\marks()") - source);
            CHECK(count == 2 && problems[0].code == 4010 && problems[1].code == 4010 &&
                  problems[0].from == badges && problems[1].from == marks);
            litryn_live_snapshot paint;
            CHECK(litryn_editor_session_snapshot(s, &paint) == LITRYN_OK);
            CHECK(snapshot_count(&paint, "5028") == 0);
        }
        if (!litryn_editor_session_authorized(s))
        {
            const litryn_editor_command trust = {.sequence = ++sequence,
                                                 .revision =
                                                     litryn_editor_session_state(s).revision,
                                                 .kind = LITRYN_EDITOR_TRUST};
            CHECK(litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(same_as_cold(s, true, &report));
        /* Drawn, not a stand-in: the paint holds the rust (or, edited, the new) colour. */
        litryn_live_snapshot paint;
        CHECK(litryn_editor_session_snapshot(s, &paint) == LITRYN_OK);
        const size_t drawn = snapshot_count(&paint, "5028");
        CHECK(drawn && drawn != SIZE_MAX);
    }
    const litryn_editor_command undo = {.sequence = ++sequence,
                                        .revision = litryn_editor_session_state(s).revision,
                                        .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    /* The undone Lua is not the bytes last granted: granted again. */
    CHECK(!litryn_editor_session_authorized(s));
    const litryn_editor_command again = {.sequence = ++sequence,
                                         .revision = litryn_editor_session_state(s).revision,
                                         .kind = LITRYN_EDITOR_TRUST};
    CHECK(litryn_editor_session_execute(s, &again, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(same_as_cold(s, true, &report));
    /* Every node the calls drew (their groups, rectangles, the path, the union and its parts, the
     * line) is generated, and none is named; the page's own rectangle, the last node, is not. */
    size_t before_length = 0;
    const unsigned char *before = litryn_editor_session_bytes(s, &before_length);
    char *kept = malloc(before_length);
    CHECK(kept != NULL);
    memcpy(kept, before, before_length);
    size_t nodes = 0;
    {
        litryn_publishing_report graph = {0};
        litryn_publishing_view view;
        CHECK(litryn_editor_session_publishing(s, litryn_editor_session_state(s).revision,
                                               &graph) == LITRYN_OK &&
              litryn_publishing_get(graph.result, &view) == LITRYN_OK);
        nodes = view.node_count;
        CHECK(nodes >= 10);
        for (size_t k = 0; k < nodes; ++k)
            CHECK(view.nodes[k].generated == (k + 1 < nodes));
        litryn_publishing_report_destroy(&graph);
    }
    for (size_t node = 0; node < nodes; ++node)
    {
        /* The page's own rectangle is the negative control: it takes each edit, and
         * Undo restores the bytes. Each other command naming a node resolves it as these do. */
        for (size_t kind = 0; kind < 5; ++kind)
        {
            char name[24];
            snprintf(name, sizeof(name), "#%zu", node);
            litryn_publishing_graphic g = {
                .page_id = "p", .kind = LITRYN_PUBLISHING_RECTANGLE, .rgb = {1, 2, 3}};
            g.id = name;
            for (size_t j = 0; j < 5; ++j)
                g.lengths[j] =
                    (litryn_quantity_length){.absolute = {j < 4, 1, false}, .em = {0, 1, false}};
            const char *subject = name;
            litryn_publishing_tree_request tree = {
                .action =
                    kind == 3 ? LITRYN_PUBLISHING_TREE_DELETE : LITRYN_PUBLISHING_TREE_TRANSLATE,
                .ids = &subject,
                .count = 1,
                .dx = {.absolute = {1, 1, false}, .em = {0, 1, false}},
                .dy = {.absolute = {0, 1, false}, .em = {0, 1, false}},
                .compact = true};
            litryn_editor_command change = {.sequence = ++sequence,
                                            .revision = litryn_editor_session_state(s).revision,
                                            .compact_source = true};
            if (kind == 0)
            {
                change.kind = LITRYN_EDITOR_GRAPHIC;
                change.graphic = &g;
                change.graphic_operation = (litryn_publishing_graphic_operation)1;
            }
            else if (kind < 3)
            {
                change.kind = kind == 1 ? LITRYN_EDITOR_GRAPHIC_PAINT : LITRYN_EDITOR_BOX_EDIT;
                change.style = name;
                /* A paint's name, or a rectangle's corner in points (box field 3). */
                change.text = kind == 1 ? "rust" : "2";
                change.length = kind == 1 ? 4 : 1;
                change.furniture_field = kind == 1 ? 0 : 3;
            }
            else
            {
                change.kind = LITRYN_EDITOR_PAGE_TREE;
                change.tree = &tree;
            }
            CHECK(litryn_editor_session_execute(s, &change, &receipt) == LITRYN_OK);
            size_t now_length = 0;
            const unsigned char *now = litryn_editor_session_bytes(s, &now_length);
            const bool same = now_length == before_length && !memcmp(now, kept, now_length);
            const bool drawn_node = node + 1 < nodes;
            if ((receipt.status != LITRYN_OK) != drawn_node || same != drawn_node)
            {
                fprintf(stderr, "node %zu, command %zu: status %d\n", node, kind,
                        (int)receipt.status);
                CHECK(false);
            }
            if (!drawn_node)
            {
                const litryn_editor_command back = {.sequence = ++sequence,
                                                    .revision =
                                                        litryn_editor_session_state(s).revision,
                                                    .kind = LITRYN_EDITOR_UNDO};
                CHECK(litryn_editor_session_execute(s, &back, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
                now = litryn_editor_session_bytes(s, &now_length);
                CHECK(now_length == before_length && !memcmp(now, kept, now_length));
            }
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        }
    }
    free(kept);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts(reuse ? "PASS a Lua command's visual, kept and verified, settles as cold after edits"
               : "PASS a Lua command's visual settles as cold after edits");
    return true;
}

/* Lua results of other kinds than a number's (LANGUAGE §9 "Results"): a colour in a fill, a
 * string, a word and a list given to an artwork's inputs, and a colour in a `\\let`, and a length
 * read after the graph in a text command's option, settle as a cold session's after edits to a
 * call's input, to a value the answer names and to the Lua, kept and verified or not; untrusted,
 * each call stands in with warning 4010 at it. */
static bool value_results_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char source[] =
        "\\let(sea: (r: 30, g: 90, b: 140), beat: [2pt, 1pt])\n"
        "\\command(ink, inputs: (deep: false), subject: deep, returns: color){ deep and 'sea' or "
        "{r = 20, g = 30, b = 50} }\n"
        "\\command(legend, returns: string){ 'Port' }\n"
        "\\command(pattern, returns: list){ 'beat' }\n"
        "\\command(step, inputs: (n: 0), subject: n, returns: length){ 11 * pt + n * pt }\n"
        "\\let(tone: \\ink)\n"
        "\\artwork(tag, inputs: (words: \"Tag\", marks: [1pt, 1pt], tint: black)){\n"
        "  \\line(x: 0mm, y: 0mm, to: (x: 20mm, y: 0mm), stroke: (paint: tint, width: 3pt, dash: "
        "marks))\n"
        "  \\frame(x: 0mm, y: 4mm, width: 30mm, height: 10mm){\\words}\n"
        "}\n"
        "\\page(p, size: a6){\n"
        "  \\rectangle(x: 10mm, y: 10mm, width: 20mm, height: 10mm, fill: \\ink(true))\n"
        "  \\rectangle(x: 10mm, y: 25mm, width: 20mm, height: 10mm, fill: tone)\n"
        "  \\tag(x: 10mm, y: 50mm, words: \\legend, marks: \\pattern, tint: \\ink(true))\n"
        "}\n"
        "\\paginate(t, size: a6){A \\format(font-size: \\step(1)){sized} word.\n\n"
        "\\block(space-before: \\step(2)){Spaced.}}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy, source,
                                                  strlen(source), NULL, 0, NULL, &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;
    litryn_live_report report;

    const struct
    {
        const char *from, *to;
    } edits[] = {
        {"fill: \\ink(true)", "fill: \\ink(false)"}, /* A call's input. */
        {"g: 90,", "g: 95,"},                        /* A value the answer names. */
        {"'Port'", "'Starboard'"},                   /* The Lua. */
        {"beat: [2pt, 1pt]", "beat: [3pt, 1pt]"},    /* A list the answer names. */
        {"\\step(1)", "\\step(4)"},                  /* A call read after the graph. */
        {"\\step(2)", "\\step(7)"},                  /* One a block's option reads. */
    };

    for (size_t i = 0; i <= sizeof(edits) / sizeof(*edits); ++i)
    {
        if (i)
        {
            size_t length = 0;
            const char *now = (const char *)litryn_editor_session_bytes(s, &length);
            const char *at = strstr(now, edits[i - 1].from);
            CHECK(at != NULL);
            const size_t start = (size_t)(at - now);
            const litryn_editor_source_change change = {start, start + strlen(edits[i - 1].from),
                                                        edits[i - 1].to, strlen(edits[i - 1].to)};
            litryn_editor_command edit = {.sequence = ++sequence,
                                          .revision = litryn_editor_session_state(s).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            CHECK(litryn_editor_session_execute(s, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        else
        {
            /* Untrusted, no Lua runs: each call stands in, with warning 4010 at it. */
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            litryn_editor_problem problems[8];
            const size_t count = litryn_editor_session_problems_from(s, 0, problems, 8);
            CHECK(count >= 1 && problems[0].code == 4010 &&
                  problems[0].from == (size_t)(strstr(source, "\\ink)") - source));
        }
        if (!litryn_editor_session_authorized(s))
        {
            const litryn_editor_command trust = {.sequence = ++sequence,
                                                 .revision =
                                                     litryn_editor_session_state(s).revision,
                                                 .kind = LITRYN_EDITOR_TRUST};
            CHECK(litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(same_as_cold(s, true, &report));
        litryn_editor_problem problems[4];
        CHECK(litryn_editor_session_problems_from(s, 0, problems, 4) == 0);
    }
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts(reuse ? "PASS Lua results of other kinds, kept and verified, settle as cold after edits"
               : "PASS Lua results of other kinds settle as cold after edits");
    return true;
}

/* Whether an id names a page, frame, story or paginate decides what a `\\ref` to it shows
 * (LANGUAGE §8, D12): a page added or renamed elsewhere turns a story's reference from missing
 * to its page and back, with the story's own bytes unchanged, as a cold session over the same
 * bytes shows it. */
static bool element_references_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char original[] =
        "\\page(cover,width:5in,height:4in){\\frame(fr,x:1in,y:1in,width:3in,height:2in)}\n"
        "\\story(aside,through:[fr]){See p\\ref(box).}\n"
        "\\paginate(main,width:5in,height:4in){Main.}\n"
        "\\page(other,width:5in,height:4in){}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                  original, sizeof(original) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;
    static const char shown_text[] = "3f"; /* A missing target's "?", in the paint's hex. */
    size_t first_shown = 0;
    const size_t other = (size_t)(strstr(original, "(other") - original) + 1;
    for (int step = 0; step < 3; ++step)
    {
        if (step == 1)
        {
            const litryn_editor_source_change rename = {other, other + 5, "box", 3};
            litryn_editor_command c = {.sequence = ++sequence,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                       .changes = &rename,
                                       .count = 1};
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        else if (step == 2)
        {
            litryn_editor_command c = {.sequence = ++sequence,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
        test_allocator_state cold_memory = {0};
        litryn_editor_session *cold = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&cold_memory), 9, &policy,
                                                      (const char *)bytes, length, NULL, 0, NULL,
                                                      &cold) == LITRYN_OK);
        litryn_live_report cold_report;
        CHECK(litryn_editor_session_prepare(cold, &cold_report) == LITRYN_OK);
        CHECK(report.phase == cold_report.phase && report.status == cold_report.status);
        litryn_live_snapshot warm, expected;
        CHECK(litryn_editor_session_snapshot(s, &warm) == LITRYN_OK &&
              litryn_editor_session_snapshot(cold, &expected) == LITRYN_OK);
        const size_t shown = snapshot_count(&warm, shown_text);
        CHECK(shown != SIZE_MAX && shown == snapshot_count(&expected, shown_text));
        /* Missing, the reference stands as `?`, its problem (2001) listed. */
        const unsigned target = 2000 + LITRYN_SEMANTIC_MISSING_TARGET;
        const size_t missing = problems_told(s, target, SIZE_MAX, NULL);
        const size_t cold_missing = problems_told(cold, target, SIZE_MAX, NULL);
        CHECK(missing == cold_missing && (missing != 0) == (step != 1));
        /* The page shows one `?` fewer while the reference reads its page. */
        CHECK(step == 0 || (step == 1 ? shown < first_shown : shown == first_shown));
        first_shown = step == 0 ? shown : first_shown;
        if (step == 1)
        {
            litryn_vector a = {0}, b = {0};
            CHECK(litryn_editor_session_facts(s, report.revision, report.publication,
                                              16 * 1024 * 1024, &a) == LITRYN_OK &&
                  litryn_editor_session_facts(cold, cold_report.revision, cold_report.publication,
                                              16 * 1024 * 1024, &b) == LITRYN_OK);
            CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
            litryn_vector_destroy(&a);
            litryn_vector_destroy(&b);
        }
        litryn_editor_session_destroy(cold);
        CHECK(!cold_memory.live_count);
    }
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts(reuse ? "PASS a reference to a page renamed elsewhere, kept and verified, shows as cold"
               : "PASS a reference to a page renamed elsewhere shows as cold");
    return true;
}

static bool generated_page_values_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    char source[8192];
    static const char words[] =
        "Some words of prose to fill the page, some words of prose to fill the page. ";
    size_t used = (size_t)snprintf(
        source, sizeof(source),
        "\\command(count){ return doc.page_count() }\n"
        "\\command(here){ return doc.page_number() }\n"
        "\\command(toc, returns: blocks){ return doc.contents{page_numbers = true} }\n"
        "\\paginate(t){\n\\toc\n\nPages: \\count().\n\nMARK\n\n\\heading{Late}\n\nOn page "
        "\\here().\n");
    for (int i = 0; i < 12; ++i)
    {
        used += (size_t)snprintf(source + used, sizeof(source) - used, "%s", words);
    }
    used += (size_t)snprintf(source + used, sizeof(source) - used, "\n}\n");
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy, source,
                                                  used, NULL, 0, NULL, &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;
    litryn_editor_command trust = {
        .sequence = ++sequence, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
    CHECK(litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(same_as_cold(s, true, &report));
    /* A long paragraph before the heading pushes it, the page number after it and the text onto
     * more pages; then less. */
    char filler[4096] = "";
    for (int i = 0; i < 40; ++i)
    {
        strcat(filler, words);
    }
    const size_t mark = (size_t)(strstr(source, "MARK") - source);
    const litryn_editor_source_change grow = {mark, mark + 4, filler, strlen(filler)};
    litryn_editor_command edit = {.sequence = ++sequence,
                                  .revision = litryn_editor_session_state(s).revision,
                                  .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                  .changes = &grow,
                                  .count = 1};
    CHECK(litryn_editor_session_execute(s, &edit, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(same_as_cold(s, true, &report));
    const litryn_editor_command undo = {.sequence = ++sequence,
                                        .revision = litryn_editor_session_state(s).revision,
                                        .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(same_as_cold(s, true, &report));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts(reuse ? "PASS generated page counts, numbers and contents, kept and verified, settle as "
                 "cold"
               : "PASS generated page counts, numbers and contents settle as cold");
    return true;
}

/* A generated note's forwarded body (doc.footnote and doc.endnote of doc.forward(body)) is typed
 * into at the foot or under \\endnotes as the call's own text anywhere else: the letter lands in
 * the call's body, and the page composes as a cold session's. So is a call in that body, with
 * other calls standing between the mark and the note. */
static bool generated_note_forward_typing(void)
{
    static const char *const notes[] = {"footnote", "endnote"};
    static const char *const bodies[][3] = {
        {"typed", "typeXd", ""},
        {"a \\in{typed}", "a \\in{typeXd}", " \\in{D} \\in{e}\n\n\\in{F}"}};
    for (size_t n = 0; n < 4; ++n)
    {
        char source[512], expected[512];
        const char *const *body = bodies[n / 2];
        const char *after = n % 2 ? "\n\n\\endnotes" : "";
        static const char text[] =
            "\\command(en, takes: inline){ return doc.%s{body = doc.forward(body)} }\n"
            "\\command(in, takes: inline){ return doc.forward(body) }\n"
            "\\paginate(t){\nAb\\en{%s} c%s.%s\n}\n";
        snprintf(source, sizeof(source), text, notes[n % 2], body[0], body[2], after);
        snprintf(expected, sizeof(expected), text, notes[n % 2], body[1], body[2], after);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1937, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_editor_receipt receipt;
        const litryn_editor_command trust = {
            .sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
        CHECK(litryn_editor_session_execute(session, &trust, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        /* The note's body is the text's last: its last letter is the last logical stop. */
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        size_t last = 0;
        for (size_t i = 0; i < geometry.count * 2; ++i)
        {
            litryn_native_edit_stop stop;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                    LITRYN_OK &&
                !stop.after && stop.logical > last)
            {
                last = stop.logical;
            }
        }
        CHECK(type_at(session, last, 0, "X", 2));
        CHECK(bytes_are(session, expected));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(same_as_cold(session, true, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS a generated note's forwarded body is typed into as the call's text");
    return true;
}

/* A call's message of any length (DEVELOPMENT "No artificial limits"), here over 1000 bytes, is its
 * problem's note whole, from a cold open and after an edit, and the text round the call is set. */
static bool long_lua_message(void)
{
    /* The call names a global of 999 bytes that is nil: its message quotes it. */
    char expected[1003];
    expected[0] = '\'';
    memset(expected + 1, 'w', 999);
    memcpy(expected + 1000, "'", 2);
    char original[1100];
    CHECK(snprintf(original, sizeof(original),
                   "\\command(bad){ return %.999s() }\n\\paginate(t){Text \\bad more.}\n",
                   expected + 1) > 0);
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                  original, strlen(original), NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    litryn_editor_receipt receipt;
    litryn_editor_command trust = {.sequence = 1,
                                   .revision = litryn_editor_session_state(s).revision,
                                   .kind = LITRYN_EDITOR_TRUST};
    CHECK(litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    for (unsigned round = 0; round < 2; ++round)
    {
        if (round)
        {
            const size_t at = (size_t)(strstr(original, "Text") - original);
            const litryn_editor_source_change change = {at, at, "More ", 5};
            litryn_editor_command edit = {.sequence = 2,
                                          .revision = litryn_editor_session_state(s).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            CHECK(litryn_editor_session_execute(s, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
        size_t length = 0;
        const char *const now = (const char *)litryn_editor_session_bytes(s, &length);
        CHECK(one_problem_says(s, &report, 3199, (size_t)(strstr(now, "\\bad more") - now),
                               expected));
    }
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a call's message of over 1000 bytes is its problem's note whole, cold and after an "
         "edit");
    return true;
}

/* A document whose commands draw in text: \gauge is itself the shape it draws (a written object),
 * \mark draws one inside the text it returns, \plate and \iplate (declared in the included file)
 * make figures, \outer forwards its body; the included file's own text calls \mark and
 * \outer{\plate} in turn, then writes objects itself: two in a line, two on lines of their own (one
 * indented), a free one and a figure. */
static const char made_part[] =
    "\\command(iplate, returns: blocks){ return doc.figure{body = {doc.group{width = 20 * mm, "
    "height = 8 * mm, body = doc.place{'chart'}}, doc.caption{body = 'Inner'}}} }\n"
    "\\paginate(u, size: a6){Part \\mark here.\n\n\\outer{\\plate}\n\n"
    "By \\rectangle(width: 3mm, height: 3mm, fill: black) and \\gauge.\n\n"
    "  \\ellipse(width: 6mm, height: 3mm, fill: black)\n\n"
    "\\chart(width: 10mm)\n\n"
    "\\rectangle(anchor: free, x: 5mm, y: 60mm, width: 9mm, height: 2mm, fill: black)Free of "
    "it.\n\n"
    "\\figure{\\chart(width: 10mm)\\caption{Own}}\n}\n";
static const char made_source[] =
    "\\artwork(chart){\\rectangle(x: 0mm, y: 0mm, width: 20mm, height: 8mm, fill: black)}\n"
    "\\command(gauge, inputs: (w: 4mm), returns: visual){ return doc.rectangle{width = w, "
    "height = 3 * mm} }\n"
    "\\command(plate, returns: blocks){ return doc.figure{body = {doc.group{width = 20 * mm, "
    "height = 8 * mm, body = doc.place{'chart'}}, doc.caption{body = 'Plate'}}} }\n"
    "\\command(mark, returns: inline){ return doc.content{'G ', doc.rectangle{width = 4 * mm, "
    "height = 3 * mm}} }\n"
    "\\command(outer, takes: blocks, returns: blocks){ return doc.block{body = "
    "doc.forward(body)} }\n"
    "\\paginate(t, size: a6){Lead \\gauge tail \\mark.\n\n\\plate\n\n\\outer{In \\mark it.\n\n"
    "\\plate}\n\n\\outer{\\iplate}\n}\n"
    "\\include(\"lib/part.litryn\")\n";

/* The session trusted and composed. */
static bool trusted_and_composed(litryn_editor_session *s, litryn_live_report *report)
{
    litryn_editor_receipt receipt;
    const litryn_editor_command trust = {.sequence = 1,
                                         .revision = litryn_editor_session_state(s).revision,
                                         .kind = LITRYN_EDITOR_TRUST};
    CHECK(litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, report) == LITRYN_OK &&
          report->phase == LITRYN_LIVE_READY && report->status == LITRYN_OK);
    return true;
}

/* A trusted session of `source` and the included file, composed. */
static bool made_session(const char *source, size_t length, litryn_live_policy *policy,
                         litryn_editor_session **out, litryn_live_report *report)
{
    *policy = session_policy();
    policy->editable = true;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1, policy, source,
                                                  length, NULL, 0, NULL, out) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(*out, "lib/part.litryn", made_part,
                                               sizeof(made_part) - 1) == LITRYN_OK);
    return trusted_and_composed(*out, report);
}

/* The included file's own trusted session within its book, composed. */
static bool made_part_session(litryn_live_policy *policy, litryn_editor_session **out,
                              litryn_live_report *report)
{
    *policy = session_policy();
    policy->editable = true;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1, policy, made_part,
                                                  sizeof(made_part) - 1, NULL, 0, NULL,
                                                  out) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(*out, "book.litryn", made_source,
                                               sizeof(made_source) - 1) == LITRYN_OK &&
          litryn_editor_session_book_context(*out, "book.litryn", "lib/part.litryn") == LITRYN_OK);
    return trusted_and_composed(*out, report);
}

/* Every change Select and Properties make to an object (its options, a move into the text, a
 * drag, a delete), sent for `figure` of `story`: each is refused, the session's own bytes `own`
 * and their revision as they were. */
static bool object_changes_refused(litryn_editor_session *s, const char *own, litryn_u64 *sequence,
                                   const char *story, size_t figure)
{
    const litryn_u64 revision = litryn_editor_session_state(s).revision;
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    static const char *const options[][2] = {
        {"width", "5mm"}, {"anchor", "top"}, {"wrap", "bounds"}, {"wrap-gap", "2mm"}};
    const size_t named = strlen(story) + 1;
    for (size_t k = 0; k < 7; ++k)
    {
        unsigned char text[96] = {0};
        size_t length = named;
        litryn_editor_command c = {.sequence = ++*sequence,
                                   .revision = revision,
                                   .target = {.publication = report.publication},
                                   .from = figure,
                                   .text = text};
        if (k < 4)
        {
            c.kind = LITRYN_EDITOR_TEXT_OBJECT_SET;
            length = (size_t)snprintf((char *)text, sizeof(text), "%s", story) + 1;
            length += (size_t)snprintf((char *)text + length, sizeof(text) - length, "%s",
                                       options[k][0]) +
                      1;
            length += (size_t)snprintf((char *)text + length, sizeof(text) - length, "%s",
                                       options[k][1]) +
                      1;
        }
        else if (k == 4)
        {
            c.kind = LITRYN_EDITOR_TEXT_OBJECT_MOVE;
            CHECK(caret_at(s, 2, &c.target)); /* In "Lead". */
            memcpy(text, story, named - 1);
            length = named - 1;
        }
        else if (k == 5)
        {
            c.kind = LITRYN_EDITOR_TEXT_OBJECT_DELETE;
            c.given = LITRYN_FORM_EXACT;
            memcpy(text, story, named - 1);
            length = named - 1;
        }
        else
        {
            /* Dragged an eighth of an inch across. */
            c.kind = LITRYN_EDITOR_FREE_MOVE;
            c.given = LITRYN_FORM_DRAGGED;
            text[7] = (unsigned char)(LITRYN_LIVE_STEPS / 8);
            text[6] = (unsigned char)((LITRYN_LIVE_STEPS / 8) >> 8);
            text[5] = (unsigned char)((LITRYN_LIVE_STEPS / 8) >> 16);
            text[4] = (unsigned char)((LITRYN_LIVE_STEPS / 8) >> 24);
            memcpy(text + 16, story, named - 1);
            length = 16 + named - 1;
        }
        c.length = length;
        litryn_editor_receipt r = {0};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK);
        CHECK(r.status != LITRYN_OK && !r.update.committed && bytes_are(s, own) &&
              litryn_editor_session_state(s).revision == revision);
    }
    return true;
}

/* A width set for the document's figure `ordinal`, as the outline sets a figure's option: refused,
 * the source and its revision as they were. */
static bool figure_option_refused(litryn_editor_session *s, litryn_u64 *sequence, unsigned ordinal)
{
    const litryn_u64 revision = litryn_editor_session_state(s).revision;
    const litryn_editor_command c = {.sequence = ++*sequence,
                                     .revision = revision,
                                     .kind = LITRYN_EDITOR_FIGURE_SET,
                                     .furniture_field = LITRYN_EDITOR_FIGURE_WIDTH,
                                     .frame_columns = ordinal,
                                     .text = (const unsigned char *)"30mm",
                                     .length = 4};
    litryn_editor_receipt r = {0};
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status != LITRYN_OK &&
          !r.update.committed && bytes_are(s, made_source) &&
          litryn_editor_session_state(s).revision == revision);
    return true;
}

/* Whether the canonical JSON holds `expected`. */
static bool json_holds(const litryn_vector *json, const char *expected)
{
    const size_t length = strlen(expected);
    for (size_t at = 0; at + length <= json->length; ++at)
    {
        if (!memcmp((const char *)json->data + at, expected, length))
        {
            return true;
        }
    }
    fprintf(stderr, "missing %s\n", expected);
    return false;
}

/* An object a call made in text no source writes (LANGUAGE §9) is listed for choosing, `generated`,
 * with the command whose call made it and, where that call stands in the document's own file, the
 * call's bytes: the innermost call written, inside a forwarded body too, and for a figure the one
 * its outline entry names, so that both choose the same call. The listing grants nothing: every
 * change Select and Properties make to such an object, and a figure's option by its ordinal, is
 * refused, the source as it was. */
static bool made_objects_name_their_call(void)
{
    litryn_live_policy policy;
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(made_session(made_source, sizeof(made_source) - 1, &policy, &s, &report));
    litryn_vector objects = {0}, outline = {0};
    CHECK(litryn_editor_session_text_objects(s, report.revision, 1u << 20, &objects) == LITRYN_OK &&
          litryn_editor_session_outline(s, report.revision, 1u << 20, &outline) == LITRYN_OK);
    char expected[192];
    const size_t gauge = (size_t)(strstr(made_source, "\\gauge tail") - made_source);
    snprintf(expected, sizeof(expected), "\"outlined\":false,\"source\":[%zu,%zu]", gauge,
             gauge + 6);
    CHECK(json_holds(&objects, "\"figure\":0,\"page\":0,\"command\":\"gauge\",\"free\":false"));
    CHECK(json_holds(&objects, expected));

    const struct
    {
        const char *call;
        size_t length;
        bool figure;
    } made[] = {
        {"\\mark.", 5, false}, {"\\plate\n\n\\outer", 6, true}, {"\\mark it", 5, false},
        {"\\plate}", 6, true}, {"\\iplate}", 7, true},
    };

    for (size_t k = 0; k < sizeof(made) / sizeof(*made); ++k)
    {
        const size_t at = (size_t)(strstr(made_source, made[k].call) - made_source);
        char name[8] = {0};
        memcpy(name, made[k].call + 1, made[k].length - 1);
        snprintf(expected, sizeof(expected),
                 "{\"story\":\"t\",\"figure\":%zu,\"page\":0,\"generated\":true,"
                 "\"command\":\"%s\",\"source\":[%zu,%zu]}",
                 k + 1, name, at, at + made[k].length);
        CHECK(json_holds(&objects, expected));
        snprintf(expected, sizeof(expected), "\"generated\":true,\"source\":[%zu,%zu]", at,
                 at + made[k].length);
        CHECK(!made[k].figure || json_holds(&outline, expected));
    }
    litryn_vector_destroy(&objects);
    litryn_vector_destroy(&outline);
    litryn_u64 sequence = 1;
    for (size_t figure = 1; figure <= 5; ++figure)
    {
        CHECK(object_changes_refused(s, made_source, &sequence, "t", figure));
    }
    /* The generated figures by their ordinal, as the outline sets a figure's option. */
    for (unsigned ordinal = 0; ordinal < 3; ++ordinal)
    {
        CHECK(figure_option_refused(s, &sequence, ordinal));
    }
    litryn_editor_session_destroy(s);
    puts("PASS an object a call made lists its call's command, and its bytes where the call stands "
         "in the document's own file (the innermost, as the outline's), and every change to it is "
         "refused");
    return true;
}

/* A written drawing, a generated drawing and a figure's picture. The names of the artwork and
 * the call share a long prefix. The stop after the call belongs to the paragraph. */
static bool drawings_keep_their_whole_names(void)
{
    static const char source[] =
        "\\artwork(weeklyharbourreportobservationsalongtheeasternwalk){"
        "\\ellipse(x: 0mm, y: 0mm, width: 3mm, height: 3mm)}\n"
        "\\command(weeklyharbourreportobservationsalongtheeasternwall, returns: inline){"
        "return doc.content{'Wall ', doc.rectangle{width = 4 * mm, height = 3 * mm}} }\n"
        "\\paginate(t, size: a6){Walk \\weeklyharbourreportobservationsalongtheeasternwalk "
        "beside the \\weeklyharbourreportobservationsalongtheeasternwall.\n\n"
        "\\figure{\\weeklyharbourreportobservationsalongtheeasternwalk\\caption{Walk}}\n}\n";
    litryn_live_policy policy;
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(made_session(source, sizeof(source) - 1, &policy, &s, &report));
    litryn_vector objects = {0};
    CHECK(litryn_editor_session_text_objects(s, report.revision, 102, &objects) ==
              LITRYN_ERROR_LIMIT &&
          !objects.data && !objects.length);
    CHECK(litryn_editor_session_text_objects(s, report.revision, 1u << 20, &objects) == LITRYN_OK);
    CHECK(json_holds(&objects, "\"command\":\"weeklyharbourreportobservationsalongtheeasternwalk\","
                               "\"free\":false"));
    CHECK(json_holds(&objects, "\"generated\":true,\"command\":"
                               "\"weeklyharbourreportobservationsalongtheeasternwall\","
                               "\"source\":["));
    CHECK(json_holds(&objects, "\"picture\":{\"command\":"
                               "\"weeklyharbourreportobservationsalongtheeasternwalk\","
                               "\"options\":["));
    litryn_vector_destroy(&objects);
    litryn_editor_session_destroy(s);
    puts("PASS objects keep their whole command names, including a figure's picture");
    return true;
}

/* Whether a shape draws the default line (LANGUAGE §5) is its own, as a figure's picture too, where
 * others are spelled alike, which share one drawing: each of three says so, a filled one none. */
static bool shapes_spelled_alike_say_their_line(void)
{
    static const char source[] =
        "\\artwork(icon){\\ellipse(x: 0mm, y: 0mm, width: 3mm, height: 3mm)}\n"
        "\\paginate(t, size: a6){Two, \\ellipse(width: 3mm, height: 3mm) and "
        "\\ellipse(width: 3mm, height: 3mm), then "
        "\\ellipse(width: 3mm, height: 3mm, fill: black) and \\icon too.\n\n"
        "\\figure{\\ellipse(width: 3mm, height: 3mm)\\caption{One}}\n}\n";
    litryn_live_policy policy;
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(made_session(source, sizeof(source) - 1, &policy, &s, &report));
    litryn_vector objects = {0};
    CHECK(litryn_editor_session_text_objects(s, report.revision, 1u << 20, &objects) == LITRYN_OK);

    static const struct
    {
        const char *from, *end;
        bool outlined;
    } written[] = {{"\\ellipse(width: 3mm, height: 3mm) and", " and", true},
                   {"\\ellipse(width: 3mm, height: 3mm), then", ", then", true},
                   {"\\ellipse(width: 3mm, height: 3mm, fill", " and ", false},
                   {"\\icon too.", " too.\n\n", false},
                   {"\\figure{", "\n}\n", true}};

    for (size_t k = 0; k < sizeof(written) / sizeof(*written); ++k)
    {
        const char *from = strstr(source, written[k].from);
        CHECK(from);
        const char *to = strstr(from, written[k].end);
        CHECK(to);
        char expected[96];
        snprintf(expected, sizeof(expected), "\"outlined\":%s,\"source\":[%zu,%zu]",
                 written[k].outlined ? "true" : "false", (size_t)(from - source),
                 (size_t)(to - source));
        CHECK(json_holds(&objects, expected));
    }
    litryn_vector_destroy(&objects);
    litryn_editor_session_destroy(s);
    puts("PASS each shape in text spelled as another says the default line it draws, a figure's "
         "picture too");
    return true;
}

/* An object of an included file's text is listed the same way whether a call written there made it
 * or the file writes it itself: `generated`, with the command that stands for it and that file.
 * No command finds one, so every change to it is refused, the source as it was. */
static bool included_objects_name_their_file(void)
{
    litryn_live_policy policy;
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(made_session(made_source, sizeof(made_source) - 1, &policy, &s, &report));
    litryn_vector objects = {0}, outline = {0};
    CHECK(litryn_editor_session_text_objects(s, report.revision, 1u << 20, &objects) == LITRYN_OK &&
          litryn_editor_session_outline(s, report.revision, 1u << 20, &outline) == LITRYN_OK);
    CHECK(json_holds(&outline, "\"story\":\"u\",\"reading\":true,\"numbered\":true,"
                               "\"generated\":true,\"sourceFile\":\"lib/part.litryn\""));
    static const char *const commands[] = {"mark",    "plate", "rectangle", "gauge",
                                           "ellipse", "chart", "rectangle", "figure"};
    const size_t count = sizeof(commands) / sizeof(*commands);
    litryn_live_object_cursor listed = {0};
    size_t returned = 0;
    for (;; ++listed.index)
    {
        litryn_live_text_object o = {0};
        litryn_live_made_by by = {0};
        const litryn_result r =
            litryn_live_listed_object_next(s->live, report.revision, 1, &listed, &o, &by);
        if (r == LITRYN_ERROR_INVALID_ARGUMENT)
        {
            break;
        }
        CHECK(r == LITRYN_OK && by.made && by.call.source_entry && listed.index == returned);
        ++returned;
    }
    CHECK(returned == count);
    litryn_u64 sequence = 1;
    for (size_t figure = 0; figure < count; ++figure)
    {
        char expected[192];
        snprintf(expected, sizeof(expected),
                 "{\"story\":\"u\",\"figure\":%zu,\"page\":1,\"generated\":true,"
                 "\"command\":\"%s\",\"file\":\"lib/part.litryn\"}",
                 figure, commands[figure]);
        CHECK(json_holds(&objects, expected));
        litryn_live_text_object o = {0};
        CHECK(litryn_live_text_object_at(s->live, report.revision, 1, figure, &o) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(object_changes_refused(s, made_source, &sequence, "u", figure));
    }
    litryn_vector_destroy(&objects);
    litryn_vector_destroy(&outline);
    /* The figure a call made there and the one written there, after the three of the main file. */
    CHECK(figure_option_refused(s, &sequence, 3) && figure_option_refused(s, &sequence, 4));
    litryn_editor_session_destroy(s);
    puts("PASS an object of an included file's text, one a call made and one written there, lists "
         "its command and that file, no command finds it, and every change to it is refused");
    return true;
}

/* How a page names the object `figure` of `story` where it paints it: 0 not at all, 1 as one Select
 * may move, 2 as one it chooses alone (`data-made`); 3 where two of its places differ. */
static unsigned page_names_object(const litryn_vector *page, const char *story, size_t figure)
{
    char named[64];
    snprintf(named, sizeof(named), " data-object=\"%s %zu\"", story, figure);
    unsigned says = 0;
    for (const char *at = (const char *)page->data; (at = strstr(at, named)) != NULL;)
    {
        at += strlen(named);
        const size_t tag = strcspn(at, ">");
        const char *const made = strstr(at, " data-made=\"\"");
        const char *const drag = strstr(at, " data-free=");
        if (made && (size_t)(made - at) < tag && drag && (size_t)(drag - at) < tag)
        {
            return 3;
        }
        const unsigned here = made && (size_t)(made - at) < tag ? 2 : 1;
        says = says && says != here ? 3 : here;
    }
    return says;
}

/* A page of a book names each object in text it paints, whichever file writes it, and says which of
 * them this session's own source does not write: those a call made, a figure and one in a line, and
 * every one of another file. So is it from the main file's session and from the included file's,
 * and a change to an object of the other file is refused there as here: a name grants nothing. */
static bool pages_name_the_objects_of_a_book(bool within)
{
    /* Whether a call made it, in the order of the text; the second figure of each kind by a call
     * within a call. */
    static const bool lead[] = {false, true, true, true, true, true};
    static const bool part[] = {true, true, false, false, false, false, false, false};
    litryn_live_policy policy;
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(within ? made_part_session(&policy, &s, &report)
                 : made_session(made_source, sizeof(made_source) - 1, &policy, &s, &report));
    if (within)
    {
        litryn_vector objects = {0};
        CHECK(litryn_editor_session_text_objects(s, report.revision, 1u << 20, &objects) ==
              LITRYN_OK);
        CHECK(json_holds(&objects, "\"command\":\"gauge\",\"file\":\"book.litryn\"}"));
        CHECK(json_holds(&objects, "\"command\":\"mark\",\"file\":\"book.litryn\"}"));
        CHECK(json_holds(&objects, "\"command\":\"rectangle\",\"free\":false"));
        CHECK(!json_holds(&objects, "\"file\":\"lib/part.litryn\""));
        litryn_vector_destroy(&objects);
    }
    litryn_live_snapshot paint;
    litryn_vector page = {0};
    CHECK(litryn_editor_session_snapshot(s, &paint) == LITRYN_OK && snapshot_whole(&paint, &page));
    /* The output holds bytes of every value: read as text, it would end at its first NUL. */
    unsigned char *const bytes = page.data;
    for (size_t i = 0; i < page.length; ++i)
    {
        bytes[i] = bytes[i] ? bytes[i] : ' ';
    }
    litryn_u64 sequence = 1;
    for (size_t figure = 0; figure < sizeof(lead) / sizeof(*lead); ++figure)
    {
        CHECK(page_names_object(&page, "t", figure) == (within || lead[figure] ? 2 : 1));
        CHECK(!within || object_changes_refused(s, made_part, &sequence, "t", figure));
    }
    for (size_t figure = 0; figure < sizeof(part) / sizeof(*part); ++figure)
    {
        CHECK(page_names_object(&page, "u", figure) == (!within || part[figure] ? 2 : 1));
        CHECK(within || object_changes_refused(s, made_source, &sequence, "u", figure));
    }
    litryn_vector_destroy(&page);
    litryn_editor_session_destroy(s);
    printf("PASS a page names each object of a book's text and says which its own file, %s, does "
           "not write; a change to one of the other file's is refused\n",
           within ? "the included one" : "the main one");
    return true;
}

/* The call that made an object is read from that object's occurrences up, never from the story's:
 * as many are read for one after 1,000 paragraphs as after 10. */
static bool made_object_call_read_alone(void)
{
    size_t steps[2] = {0};
    for (size_t k = 0; k < 2; ++k)
    {
        static const char head[] =
            "\\command(mark, returns: inline){ return doc.content{'G ', doc.rectangle{width = "
            "4 * mm, height = 3 * mm}} }\n\\paginate(t, size: a6){";
        static const char paragraph[] = "A paragraph of words.\n\n";
        static const char tail[] = "Last \\mark.\n}\n";
        const size_t paragraphs = k ? 1000 : 10;
        const size_t length =
            sizeof(head) - 1 + paragraphs * (sizeof(paragraph) - 1) + sizeof(tail) - 1;
        char *const source = malloc(length + 1);
        CHECK(source != NULL);
        char *at = source;
        memcpy(at, head, sizeof(head) - 1);
        at += sizeof(head) - 1;
        for (size_t i = 0; i < paragraphs; ++i, at += sizeof(paragraph) - 1)
        {
            memcpy(at, paragraph, sizeof(paragraph) - 1);
        }
        memcpy(at, tail, sizeof(tail));
        litryn_live_policy policy;
        litryn_editor_session *s = NULL;
        litryn_live_report report;
        CHECK(made_session(source, length, &policy, &s, &report));
        const size_t call = (size_t)(strstr(source, "\\mark.") - source);
        bool found = false;
        for (litryn_live_object_cursor cursor = {0};; ++cursor.index)
        {
            litryn_live_text_object o = {0};
            litryn_live_made_by by = {0};
            const litryn_result r =
                litryn_live_listed_object_next(s->live, report.revision, 0, &cursor, &o, &by);
            if (r == LITRYN_ERROR_INVALID_ARGUMENT)
            {
                break;
            }
            CHECK(r == LITRYN_OK && by.made && !found);
            CHECK(by.call.start == call && by.call.length == 5 && by.steps);
            steps[k] = by.steps;
            found = true;
        }
        CHECK(found);
        litryn_editor_session_destroy(s);
        free(source);
    }
    CHECK(steps[0] == steps[1]);
    printf("PASS the call that made an object is read in %zu steps after 10 paragraphs and after "
           "1000\n",
           steps[0]);
    return true;
}

static bool session_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(trust_follows_lua_bytes(false));
    SESSION_CASE(trust_follows_lua_bytes(true));
    SESSION_CASE(generated_notes_equal_cold(false));
    SESSION_CASE(generated_notes_equal_cold(true));
    SESSION_CASE(generated_note_forward_typing());
    SESSION_CASE(element_references_equal_cold(false));
    SESSION_CASE(element_references_equal_cold(true));
    SESSION_CASE(generated_page_values_equal_cold(false));
    SESSION_CASE(generated_page_values_equal_cold(true));
    SESSION_CASE(lua_pictures_in_queries(0));
    SESSION_CASE(lua_pictures_in_queries(1));
    SESSION_CASE(lua_pictures_in_queries(2));
    SESSION_CASE(generated_visuals_equal_cold(false));
    SESSION_CASE(generated_visuals_equal_cold(true));
    SESSION_CASE(value_results_equal_cold(false));
    SESSION_CASE(value_results_equal_cold(true));
    SESSION_CASE(library_visual_places_artwork(false));
    SESSION_CASE(library_visual_places_artwork(true));
    SESSION_CASE(made_pictures_keep_their_options());
    SESSION_CASE(visual_calls_in_text_equal_cold(0));
    SESSION_CASE(visual_calls_in_text_equal_cold(1));
    SESSION_CASE(visual_calls_in_text_equal_cold(2));
    SESSION_CASE(generated_image_equal_cold(false));
    SESSION_CASE(generated_image_equal_cold(true));
    SESSION_CASE(lua_objects_equal_cold(0));
    SESSION_CASE(lua_objects_equal_cold(1));
    SESSION_CASE(lua_objects_equal_cold(2));
    SESSION_CASE(sized_frames_hold_lua());
    SESSION_CASE(failing_values_stand_alone());
    SESSION_CASE(failing_calls_equal_cold(0));
    SESSION_CASE(failing_calls_equal_cold(1));
    SESSION_CASE(limits_equal_cold(0));
    SESSION_CASE(limits_equal_cold(1));
    SESSION_CASE(drawn_elsewhere_equals_cold(0));
    SESSION_CASE(drawn_elsewhere_equals_cold(1));
    SESSION_CASE(lua_figure_file_equal_cold(false));
    SESSION_CASE(lua_figure_file_equal_cold(true));
    SESSION_CASE(generated_figures_equal_cold(false));
    SESSION_CASE(generated_figures_equal_cold(true));
    SESSION_CASE(stand_ins_equal_cold(false));
    SESSION_CASE(stand_ins_equal_cold(true));
    SESSION_CASE(long_problem_set_as_text());
    SESSION_CASE(file_stand_ins_equal_cold(false));
    SESSION_CASE(file_stand_ins_equal_cold(true));
    SESSION_CASE(missing_files_equal_cold(false));
    SESSION_CASE(missing_files_equal_cold(true));
    SESSION_CASE(library_names_equal_cold(false));
    SESSION_CASE(library_names_equal_cold(true));
    SESSION_CASE(declarations_share_lines());
    SESSION_CASE(left_out_equal_cold(false));
    SESSION_CASE(left_out_equal_cold(true));
    SESSION_CASE(left_out_marks_where_it_stood());
    SESSION_CASE(layout_stand_ins_equal_cold(false));
    SESSION_CASE(layout_stand_ins_equal_cold(true));
    SESSION_CASE(wrap_stand_ins_equal_cold(false));
    SESSION_CASE(wrap_stand_ins_equal_cold(true));
    SESSION_CASE(text_stand_ins_equal_cold());
    SESSION_CASE(long_lua_message());
    SESSION_CASE(drawings_keep_their_whole_names());
    SESSION_CASE(shapes_spelled_alike_say_their_line());
    SESSION_CASE(made_objects_name_their_call());
    SESSION_CASE(included_objects_name_their_file());
    SESSION_CASE(pages_name_the_objects_of_a_book(false));
    SESSION_CASE(pages_name_the_objects_of_a_book(true));
    SESSION_CASE(made_object_call_read_alone());
    return passed;
}

#undef SESSION_CASE

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    if (argc == 2 && !strcmp(argv[1], "--left-out"))
    {
        const bool passed = left_out_equal_cold(false) && left_out_equal_cold(true) &&
                            left_out_marks_where_it_stood() && layout_stand_ins_equal_cold(false) &&
                            layout_stand_ins_equal_cold(true) && wrap_stand_ins_equal_cold(false) &&
                            wrap_stand_ins_equal_cold(true) && text_stand_ins_equal_cold();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--lua-objects"))
    {
        /* Visuals Lua makes in text alone, as --trust and the full run also run them. */
        const bool passed = lua_objects_equal_cold(0) && lua_objects_equal_cold(1) &&
                            lua_objects_equal_cold(2) && lua_figure_file_equal_cold(false) &&
                            lua_figure_file_equal_cold(true) && lua_pictures_in_queries(0) &&
                            lua_pictures_in_queries(1) && lua_pictures_in_queries(2);
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--trust"))
    {
        const bool passed =
            trust_follows_lua_bytes(false) && trust_follows_lua_bytes(true) &&
            generated_notes_equal_cold(false) && generated_notes_equal_cold(true) &&
            generated_note_forward_typing() && element_references_equal_cold(false) &&
            element_references_equal_cold(true) && generated_page_values_equal_cold(false) &&
            generated_page_values_equal_cold(true) && generated_visuals_equal_cold(false) &&
            generated_visuals_equal_cold(true) && value_results_equal_cold(false) &&
            value_results_equal_cold(true) && visual_calls_in_text_equal_cold(0) &&
            visual_calls_in_text_equal_cold(1) && visual_calls_in_text_equal_cold(2) &&
            generated_image_equal_cold(false) && generated_image_equal_cold(true) &&
            lua_objects_equal_cold(0) && lua_objects_equal_cold(1) && lua_objects_equal_cold(2) &&
            lua_figure_file_equal_cold(false) && lua_figure_file_equal_cold(true) &&
            generated_figures_equal_cold(false) && generated_figures_equal_cold(true) &&
            library_visual_places_artwork(false) && library_visual_places_artwork(true);
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    return run_case_lists(argc, argv, session_cases, NULL, &fonts);
}
