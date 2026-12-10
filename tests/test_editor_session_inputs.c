/* Artwork inputs, text bodies and the words and styles they name, each equal to a cold session. */
#include "test_editor_session.h"

/* A colour `\let` renamed, with its use, like a built-in colour (LANGUAGE §12 "Names") is an
 * error at its declaration, left out with what reads it, and back on Undo, as a cold session over
 * the same bytes shows it. */
static bool word_names_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char original[] = "\\let(ink:(r:1,g:2,b:3))\n\\style(p,align:center,color:ink)\n"
                                   "\\paginate(main,width:5in,height:4in){\\block(p){Centred.}}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                  original, sizeof(original) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;
    const size_t declared = (size_t)(strstr(original, "ink:") - original);
    const size_t used = (size_t)(strstr(original, ":ink)") - original) + 1;
    for (int step = 0; step < 3; ++step)
    {
        if (step == 1)
        {
            const litryn_editor_source_change rename[] = {{declared, declared + 3, "black", 5},
                                                          {used, used + 3, "black", 5}};
            litryn_editor_command c = {.sequence = ++sequence,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                       .changes = rename,
                                       .count = 2};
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
        /* The renamed value is left out, and so is the option reading it: each is listed, the
         * rest composing. */
        litryn_editor_problem listed[4];
        CHECK(report.phase == LITRYN_LIVE_READY &&
              (litryn_editor_session_problems_from(s, &report, 0, listed, 4) != 0) == (step == 1));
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
    puts(reuse ? "PASS a value renamed like a word, kept and verified, refuses as cold"
               : "PASS a value renamed like a word refuses as cold");
    return true;
}

/* An artwork frame's style is its object style (LANGUAGE §6): changing its font size changes
 * nothing its text shows, its fill repaints the frame, and wrapping the text in a \\block of it
 * sets the text; each edit and its Undo equal a cold session, with plans kept and verified too. */
static bool artwork_frame_style_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char original[] =
        "\\document(decorations:[folio])\n"
        "\\style(big,font-size:20pt,fill:(r:200,g:40,b:40))\n"
        "\\artwork(folio){\\frame(t,x:0.5in,y:3.2in,width:3in,height:0.6in,style:big){Folio}}\n"
        "\\paginate(main,width:5in,height:4in){Body text.}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                  original, sizeof(original) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;
    const size_t size = (size_t)(strstr(original, "20pt") - original);
    const size_t red = (size_t)(strstr(original, "r:200") - original);
    const size_t text = (size_t)(strstr(original, "{Folio}") - original);
    const litryn_editor_source_change steps[] = {
        {size, size + 2, "30", 2},
        {red, red + 5, "r:10", 4},
        /* "r:10" is one byte shorter, so the text's first byte is one earlier. */
        {text, text + 5, "\\block(big){Folio}", 18},
    };
    litryn_vector first = {0};
    for (size_t step = 0; step < 5; ++step)
    {
        if (step >= 1 && step <= 3)
        {
            litryn_editor_command c = {.sequence = ++sequence,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                       .changes = &steps[step - 1],
                                       .count = 1};
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        else if (step == 4)
        {
            for (int k = 0; k < 3; ++k)
            {
                litryn_editor_command c = {.sequence = ++sequence,
                                           .revision = litryn_editor_session_state(s).revision,
                                           .kind = LITRYN_EDITOR_UNDO};
                CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
            }
        }
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
        test_allocator_state cold_memory = {0};
        litryn_editor_session *cold = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&cold_memory), 9, &policy,
                                                      (const char *)bytes, length, NULL, 0, NULL,
                                                      &cold) == LITRYN_OK);
        litryn_live_report cold_report;
        CHECK(litryn_editor_session_prepare(cold, &cold_report) == LITRYN_OK &&
              cold_report.phase == LITRYN_LIVE_READY);
        litryn_vector a = {0}, b = {0};
        CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 16 * 1024 * 1024,
                                          &a) == LITRYN_OK &&
              litryn_editor_session_facts(cold, cold_report.revision, cold_report.publication,
                                          16 * 1024 * 1024, &b) == LITRYN_OK);
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        litryn_vector_destroy(&b);
        litryn_editor_session_destroy(cold);
        CHECK(!cold_memory.live_count);
        if (step == 0)
        {
            first = a;
            continue;
        }
        /* The font size alone reaches nothing; the fill and the wrapped text do; Undo restores. */
        const bool same = a.length == first.length && !memcmp(a.data, first.data, a.length);
        litryn_vector_destroy(&a);
        CHECK(same == (step == 1 || step == 4));
    }
    litryn_vector_destroy(&first);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts(reuse ? "PASS an artwork frame's object style and its wrapped text, kept and verified, "
                 "equal cold"
               : "PASS an artwork frame's object style and its wrapped text equal cold");
    return true;
}

/* `\\body` inside an artwork frame's other text (LANGUAGE §3) shows each use's body: two uses
 * of one artwork on a page with different bodies, one holding a page reference; editing only a
 * use's body, then only the frame's other text, then the reference's target, and Undo; each equal
 * to a cold session, with plans kept and verified too. */
static bool text_body_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char original[] =
        "\\artwork(tag){\\frame(t,x:0in,y:0in,width:3in,height:0.6in){Tag: \\body end}}\n"
        "\\page(p,width:5in,height:4in){\\tag(x:0.5in,y:0.5in){Alpha}\n"
        "\\tag(x:0.5in,y:2in){Beta on \\ref(q)}}\n"
        "\\page(q,width:5in,height:4in)\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                  original, sizeof(original) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;
    const size_t alpha = (size_t)(strstr(original, "{Alpha}") - original) + 1;
    const size_t tag = (size_t)(strstr(original, "Tag:") - original);
    const size_t second = (size_t)(strstr(original, "\\page(q") - original);
    const litryn_editor_source_change steps[] = {
        {alpha, alpha + 5, "Alpha one", 9},
        /* "Label:" before the first use's body: everything after moves on by four bytes. */
        {tag, tag + 4, "Label:", 6},
        /* A page before q: the reference in the second use's body reads page 3. */
        {second, second, "\\page(o,width:5in,height:4in)\n", 30},
    };
    litryn_vector first = {0};
    for (size_t step = 0; step < 5; ++step)
    {
        if (step >= 1 && step <= 3)
        {
            litryn_editor_source_change change = steps[step - 1];
            if (step == 3)
            {
                change.from += 6;
                change.to += 6;
            }
            litryn_editor_command c = {.sequence = ++sequence,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                       .changes = &change,
                                       .count = 1};
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        else if (step == 4)
        {
            for (int k = 0; k < 3; ++k)
            {
                litryn_editor_command c = {.sequence = ++sequence,
                                           .revision = litryn_editor_session_state(s).revision,
                                           .kind = LITRYN_EDITOR_UNDO};
                CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
            }
        }
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
        test_allocator_state cold_memory = {0};
        litryn_editor_session *cold = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&cold_memory), 9, &policy,
                                                      (const char *)bytes, length, NULL, 0, NULL,
                                                      &cold) == LITRYN_OK);
        litryn_live_report cold_report;
        CHECK(litryn_editor_session_prepare(cold, &cold_report) == LITRYN_OK &&
              cold_report.phase == LITRYN_LIVE_READY);
        litryn_vector a = {0}, b = {0};
        CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 16 * 1024 * 1024,
                                          &a) == LITRYN_OK &&
              litryn_editor_session_facts(cold, cold_report.revision, cold_report.publication,
                                          16 * 1024 * 1024, &b) == LITRYN_OK);
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        litryn_vector_destroy(&b);
        litryn_editor_session_destroy(cold);
        CHECK(!cold_memory.live_count);
        if (step == 0)
        {
            first = a;
            continue;
        }
        /* Each edit reaches what is shown; Undo restores it. */
        const bool same = a.length == first.length && !memcmp(a.data, first.data, a.length);
        litryn_vector_destroy(&a);
        CHECK(same == (step == 4));
    }
    litryn_vector_destroy(&first);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts(reuse ? "PASS \\body in an artwork frame's text, its uses' bodies and the frame's text "
                 "edited, kept and verified, equal cold"
               : "PASS \\body in an artwork frame's text, its uses' bodies and the frame's text "
                 "edited, equal cold");
    return true;
}

/* Objects in repeated text (LANGUAGE §3, §5): a drawn shape, an artwork's use with and without
 * inputs and a `returns: visual` call in an artwork frame's own text, in a use's body on a page and
 * in a decoration's body over a paginate's pages settle as a cold trusted session's after edits to
 * each, to the used artwork's declaration and to the command's Lua with every call's bytes the
 * same, then Undo restores the source. mode 0: cold; 1: reused and verified; 2: the worker's
 * policy. */
static bool repeated_text_objects_equal_cold(int mode)
{
    const bool reuse = mode != 0;
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries_elsewhere = true;
    static const char source[] =
        "\\let(rust: (r: 180, g: 80, b: 40))\n"
        "\\command(badge, inputs: (w: 3mm), returns: visual){\n"
        "  return doc.rectangle{width = w, height = 3 * mm, fill = 'rust'}\n"
        "}\n"
        "\\artwork(dot, inputs: (tone: (r: 0, g: 0, b: 0), size: 3mm)){\\rectangle(width: size, "
        "height: 3mm, fill: tone)}\n"
        "\\artwork(plain){\\ellipse(width: 2mm, height: 2mm, fill: rust)}\n"
        "\\artwork(tag){\\frame(t, x: 0in, y: 0in, width: 3in, height: 0.5in){Tag "
        "\\rectangle(width: "
        "2mm, height: 4mm, fill: rust) \\plain \\dot(tone: rust) \\badge(w: 2mm): \\body}}\n"
        "\\paginate(t, width: 4in, height: 3in, margin: 0.75in, decorations: [\\tag{Deco "
        "\\rectangle(width: 3mm, height: 2mm, fill: rust) \\plain \\dot(size: 5mm) \\badge(w: 4mm) "
        "end}]){One.\n\nTwo.\n\nThree.\n\nFour.\n\nFive.\n\nSix.}\n"
        "\\page(p, width: 4in, height: 3in){\\tag(x: 0.5in, y: 0.5in){Alpha \\rectangle(width: "
        "3mm, "
        "height: 2mm, fill: rust) \\plain \\dot(tone: rust, size: 4mm) \\badge(w: 5mm) close}}\n";
    /* Three pages of repeated text, each with its drawn objects, hold more than the default
     * table's live allocations. */
    static test_allocation tracking[16384];
    memset(tracking, 0, sizeof(tracking));
    test_allocator_state memory = {.tracking = tracking, .tracking_capacity = 16384};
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

    const struct
    {
        const char *from, *to;
    } edits[] = {
        {"size: 3mm)){", "size: 6mm)){"},       /* The used artwork's declaration. */
        {"height = 3 * mm", "height = 5 * mm"}, /* The command's Lua, the same calls. */
        {"Alpha \\rectangle(width: 3mm", "Alpha \\rectangle(width: 6mm"}, /* A use's body. */
        {"Deco ", "Deco more "},                              /* Text in a decoration's body. */
        {"\\dot(size: 5mm)", "\\dot(size: 8mm, tone: rust)"}, /* Its input use. */
        {"Tag ", "Tag \\ellipse(width: 3mm, height: 3mm, fill: rust) "}, /* The frame's text. */
        {"Alpha ", "Alpha \\badge(w: 1mm) "},          /* A call typed anew in a body. */
        {"Two.", "Two.\n\nTwo more.\n\nAnd more."},    /* A page more for the decoration. */
        {"\\plain \\dot(tone: rust, size: 4mm) ", ""}, /* Objects removed whole. */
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
    puts(mode == 2 ? "PASS objects in repeated text, under the worker's policy, settle as cold "
                     "after edits"
         : mode == 1
             ? "PASS objects in repeated text, kept and verified, settle as cold after edits"
             : "PASS objects in repeated text settle as cold after edits");
    return true;
}

/* A use of an artwork written in text giving it inputs (LANGUAGE §3, §5) is drawn and sized as
 * its inputs make it: a paint input, then a size input that rebreaks its line, the colour a value
 * names, the artwork's own declaration, text typed before the uses, and Undo of all five; each
 * equal to a cold session, with plans kept and verified too. */
static bool text_inputs_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char original[] =
        "\\let(rust: (r: 180, g: 80, b: 40), sand: (r: 222, g: 203, b: 164))\n"
        "\\artwork(dot, inputs: (tone: (r: 0, g: 0, b: 0), size: 3mm)){\\rectangle(width: size, "
        "height: 3mm, fill: tone)}\n"
        "\\paginate(t, width: 3in, height: 3in){Words \\dot(tone: rust) and some words "
        "\\dot(size: 6mm) to fill a line or two of the page, words and words and words.}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                  original, sizeof(original) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;

    /* Each found in the bytes as they stand before it. */
    static const struct
    {
        const char *find, *replace;
    } steps[] = {
        {"tone: rust)", "tone: sand)"},
        {"size: 6mm)", "size: 40mm)"},
        {"(r: 222, g: 203", "(r: 20, g: 203"},
        {"height: 3mm, fill", "height: 5mm, fill"},
        {"{Words", "{Many words"},
    };

    const size_t count = sizeof(steps) / sizeof(steps[0]);
    litryn_vector first = {0};
    for (size_t step = 0; step <= count + 1; ++step)
    {
        if (step >= 1 && step <= count)
        {
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
            const char *at = strstr((const char *)bytes, steps[step - 1].find);
            CHECK(at != NULL);
            const size_t from = (size_t)(at - (const char *)bytes);
            const litryn_editor_source_change change = {from, from + strlen(steps[step - 1].find),
                                                        steps[step - 1].replace,
                                                        strlen(steps[step - 1].replace)};
            litryn_editor_command c = {.sequence = ++sequence,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                       .changes = &change,
                                       .count = 1};
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        else if (step == count + 1)
        {
            for (size_t k = 0; k < count; ++k)
            {
                litryn_editor_command c = {.sequence = ++sequence,
                                           .revision = litryn_editor_session_state(s).revision,
                                           .kind = LITRYN_EDITOR_UNDO};
                CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
            }
        }
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
        test_allocator_state cold_memory = {0};
        litryn_editor_session *cold = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&cold_memory), 9, &policy,
                                                      (const char *)bytes, length, NULL, 0, NULL,
                                                      &cold) == LITRYN_OK);
        litryn_live_report cold_report;
        CHECK(litryn_editor_session_prepare(cold, &cold_report) == LITRYN_OK &&
              cold_report.phase == LITRYN_LIVE_READY);
        litryn_vector a = {0}, b = {0};
        CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 16 * 1024 * 1024,
                                          &a) == LITRYN_OK &&
              litryn_editor_session_facts(cold, cold_report.revision, cold_report.publication,
                                          16 * 1024 * 1024, &b) == LITRYN_OK);
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        litryn_vector_destroy(&b);
        litryn_editor_session_destroy(cold);
        CHECK(!cold_memory.live_count);
        if (step == 0)
        {
            first = a;
            continue;
        }
        /* Each edit reaches what is shown; Undo restores it. */
        const bool same = a.length == first.length && !memcmp(a.data, first.data, a.length);
        litryn_vector_destroy(&a);
        CHECK(same == (step == count + 1));
    }
    litryn_vector_destroy(&first);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts(reuse
             ? "PASS an artwork's use in text giving inputs, edited, kept and verified, equal cold"
             : "PASS an artwork's use in text giving inputs, edited, equal cold");
    return true;
}

/* Choices of values and a required length (LANGUAGE §3 "Inputs"): a use's length chosen, a
 * string chosen, a required length changed, the choice reordered (a new default) and given a new
 * first value, and Undo of all five; each equal to a cold session, with plans kept and verified. */
static bool valued_choices_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char original[] =
        "\\artwork(mark, inputs: (size: \\choice([2mm, 4mm, 6mm]), legend: \\choice([\"Port\", "
        "\"Starboard\"]), depth: length)){\\rectangle(width: size, height: depth, fill: (r: 9, g: "
        "9, b: 9)) \\frame(x: 0mm, y: 8mm, width: 30mm, height: 6mm){\\legend}}\n"
        "\\page(p, width: 4in, height: 3in){\\mark(x: 1in, y: 1in, depth: 3mm) \\mark(x: 2in, y: "
        "1in, size: 4mm, depth: 5mm)}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                  original, sizeof(original) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;

    /* Each found in the bytes as they stand before it. */
    static const struct
    {
        const char *find, *replace;
    } steps[] = {
        {"size: 4mm, depth", "size: 6mm, depth"},
        {"y: 1in, depth: 3mm", "y: 1in, legend: \"Starboard\", depth: 3mm"},
        {"depth: 5mm", "depth: 7mm"},
        {"[2mm, 4mm, 6mm]", "[4mm, 2mm, 6mm]"},
        {"\"Port\", ", "\"Bow\", \"Port\", "},
    };

    const size_t count = sizeof(steps) / sizeof(steps[0]);
    litryn_vector first = {0};
    for (size_t step = 0; step <= count + 1; ++step)
    {
        if (step >= 1 && step <= count)
        {
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
            const char *at = strstr((const char *)bytes, steps[step - 1].find);
            CHECK(at != NULL);
            const size_t from = (size_t)(at - (const char *)bytes);
            const litryn_editor_source_change change = {from, from + strlen(steps[step - 1].find),
                                                        steps[step - 1].replace,
                                                        strlen(steps[step - 1].replace)};
            litryn_editor_command c = {.sequence = ++sequence,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                       .changes = &change,
                                       .count = 1};
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        else if (step == count + 1)
        {
            for (size_t k = 0; k < count; ++k)
            {
                litryn_editor_command c = {.sequence = ++sequence,
                                           .revision = litryn_editor_session_state(s).revision,
                                           .kind = LITRYN_EDITOR_UNDO};
                CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
            }
        }
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
        test_allocator_state cold_memory = {0};
        litryn_editor_session *cold = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&cold_memory), 9, &policy,
                                                      (const char *)bytes, length, NULL, 0, NULL,
                                                      &cold) == LITRYN_OK);
        litryn_live_report cold_report;
        CHECK(litryn_editor_session_prepare(cold, &cold_report) == LITRYN_OK &&
              cold_report.phase == LITRYN_LIVE_READY);
        litryn_vector a = {0}, b = {0};
        CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 16 * 1024 * 1024,
                                          &a) == LITRYN_OK &&
              litryn_editor_session_facts(cold, cold_report.revision, cold_report.publication,
                                          16 * 1024 * 1024, &b) == LITRYN_OK);
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        litryn_vector_destroy(&b);
        litryn_editor_session_destroy(cold);
        CHECK(!cold_memory.live_count);
        if (step == 0)
        {
            first = a;
            continue;
        }
        /* Each edit reaches what is shown; Undo restores it. */
        const bool same = a.length == first.length && !memcmp(a.data, first.data, a.length);
        litryn_vector_destroy(&a);
        CHECK(same == (step == count + 1));
    }
    litryn_vector_destroy(&first);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts(reuse ? "PASS choices of values and a required length, edited, kept and verified, equal "
                 "cold"
               : "PASS choices of values and a required length, edited, equal cold");
    return true;
}

/* An artwork with a text frame used in text (LANGUAGE §3): its frame's text is set where the
 * use stands, so typing before the use moves that text along its line, to the next line and to
 * the next page (its page number following), editing the frame's text or geometry shows, a second
 * use before it and both removed; Undo restores it. Each equal to a cold session, with plans kept
 * and verified too. */
static bool artwork_text_in_text_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char original[] =
        "\\artwork(card){\\rectangle(width: 20mm, height: 6mm, fill: (r: 230, g: 230, b: 230)) "
        "\\frame(x: 1mm, y: 0mm, width: 18mm, height: 6mm){Lab \\page-number}}\n"
        "\\paginate(t, width: 3in, height: 2in, margin: 0.5in){Words \\card two and some words "
        "to fill a line.}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                  original, sizeof(original) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;

    /* Each found in the bytes as they stand before it. */
    static const struct
    {
        const char *find, *replace;
    } steps[] = {
        {"{Words", "{Many words"},
        {"Many words", "Many more words written before it"},
        {"{Lab", "{Label"},
        {"{Many", "{One.\n\nTwo.\n\nThree.\n\nFour.\n\nFive.\n\nMany"},
        {"y: 0mm", "y: 0.5mm"},
        {"it \\card two", "it \\card \\card two"},
        {"it \\card \\card two", "it two"},
    };

    const size_t count = sizeof(steps) / sizeof(steps[0]);
    litryn_vector first = {0};
    for (size_t step = 0; step <= count + 1; ++step)
    {
        if (step >= 1 && step <= count)
        {
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
            const char *at = strstr((const char *)bytes, steps[step - 1].find);
            CHECK(at != NULL);
            const size_t from = (size_t)(at - (const char *)bytes);
            const litryn_editor_source_change change = {from, from + strlen(steps[step - 1].find),
                                                        steps[step - 1].replace,
                                                        strlen(steps[step - 1].replace)};
            litryn_editor_command c = {.sequence = ++sequence,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                       .changes = &change,
                                       .count = 1};
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        else if (step == count + 1)
        {
            for (size_t k = 0; k < count; ++k)
            {
                litryn_editor_command c = {.sequence = ++sequence,
                                           .revision = litryn_editor_session_state(s).revision,
                                           .kind = LITRYN_EDITOR_UNDO};
                CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
            }
        }
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
        test_allocator_state cold_memory = {0};
        litryn_editor_session *cold = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&cold_memory), 9, &policy,
                                                      (const char *)bytes, length, NULL, 0, NULL,
                                                      &cold) == LITRYN_OK);
        litryn_live_report cold_report;
        CHECK(litryn_editor_session_prepare(cold, &cold_report) == LITRYN_OK &&
              cold_report.phase == LITRYN_LIVE_READY);
        litryn_vector a = {0}, b = {0};
        CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 16 * 1024 * 1024,
                                          &a) == LITRYN_OK &&
              litryn_editor_session_facts(cold, cold_report.revision, cold_report.publication,
                                          16 * 1024 * 1024, &b) == LITRYN_OK);
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        litryn_vector_destroy(&b);
        litryn_editor_session_destroy(cold);
        CHECK(!cold_memory.live_count);
        if (step == 0)
        {
            first = a;
            continue;
        }
        /* Each edit reaches what is shown; Undo restores it. */
        const bool same = a.length == first.length && !memcmp(a.data, first.data, a.length);
        litryn_vector_destroy(&a);
        CHECK(same == (step == count + 1));
    }
    litryn_vector_destroy(&first);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts(reuse ? "PASS an artwork with a text frame in text, moved along its line, to the next "
                 "line and page and its text edited, kept and verified, equal cold"
               : "PASS an artwork with a text frame in text, moved along its line, to the next "
                 "line and page and its text edited, equal cold");
    return true;
}

/* An artwork frame's fill and stroke paint read from its artwork's inputs (LANGUAGE §3): a use's
 * fill input, a decoration's stroke input, a value one names, the default, a use's input removed
 * and Undo of all five; each equal to a cold session, with plans kept and verified too. */
static bool frame_paint_inputs_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char original[] =
        "\\let(rust: (r: 180, g: 80, b: 40), sand: (r: 222, g: 203, b: 164))\n"
        "\\artwork(tag, inputs: (tone: sand, edge: color)){\\frame(t, x: 0in, y: 0in, width: 2in, "
        "height: 0.5in, fill: tone, stroke: (paint: edge, width: 1pt)){Tag \\body}}\n"
        "\\paginate(r, width: 4in, height: 3in, decorations: [\\tag(edge: rust){Deco}]){Text.}\n"
        "\\page(p, width: 4in, height: 3in){\\tag(x: 0.5in, y: 0.5in, tone: rust, edge: "
        "sand){One}}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                  original, sizeof(original) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;

    /* Each found in the bytes as they stand before it. */
    static const struct
    {
        const char *find, *replace;
    } steps[] = {
        {"tone: rust, edge: sand", "tone: (r: 0, g: 90, b: 40), edge: sand"},
        {"[\\tag(edge: rust)", "[\\tag(edge: (r: 10, g: 20, b: 30))"},
        {"(r: 222, g: 203", "(r: 20, g: 203"},
        {"inputs: (tone: sand,", "inputs: (tone: rust,"},
        {"tone: (r: 0, g: 90, b: 40), ", ""},
    };

    const size_t count = sizeof(steps) / sizeof(steps[0]);
    litryn_vector first = {0};
    for (size_t step = 0; step <= count + 1; ++step)
    {
        if (step >= 1 && step <= count)
        {
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
            const char *at = strstr((const char *)bytes, steps[step - 1].find);
            CHECK(at != NULL);
            const size_t from = (size_t)(at - (const char *)bytes);
            const litryn_editor_source_change change = {from, from + strlen(steps[step - 1].find),
                                                        steps[step - 1].replace,
                                                        strlen(steps[step - 1].replace)};
            litryn_editor_command c = {.sequence = ++sequence,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                       .changes = &change,
                                       .count = 1};
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        else if (step == count + 1)
        {
            for (size_t k = 0; k < count; ++k)
            {
                litryn_editor_command c = {.sequence = ++sequence,
                                           .revision = litryn_editor_session_state(s).revision,
                                           .kind = LITRYN_EDITOR_UNDO};
                CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
            }
        }
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
        test_allocator_state cold_memory = {0};
        litryn_editor_session *cold = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&cold_memory), 9, &policy,
                                                      (const char *)bytes, length, NULL, 0, NULL,
                                                      &cold) == LITRYN_OK);
        litryn_live_report cold_report;
        CHECK(litryn_editor_session_prepare(cold, &cold_report) == LITRYN_OK &&
              cold_report.phase == LITRYN_LIVE_READY);
        litryn_vector a = {0}, b = {0};
        CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 16 * 1024 * 1024,
                                          &a) == LITRYN_OK &&
              litryn_editor_session_facts(cold, cold_report.revision, cold_report.publication,
                                          16 * 1024 * 1024, &b) == LITRYN_OK);
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        litryn_vector_destroy(&b);
        litryn_editor_session_destroy(cold);
        CHECK(!cold_memory.live_count);
        if (step == 0)
        {
            first = a;
            continue;
        }
        /* Each edit reaches what is shown; Undo restores it. */
        const bool same = a.length == first.length && !memcmp(a.data, first.data, a.length);
        litryn_vector_destroy(&a);
        CHECK(same == (step == count + 1));
    }
    litryn_vector_destroy(&first);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts(reuse ? "PASS an artwork frame's paint from its inputs, edited, kept and verified, equal "
                 "cold"
               : "PASS an artwork frame's paint from its inputs, edited, equal cold");
    return true;
}

/* String inputs shown in an artwork frame's text (LANGUAGE §3): a use's string, a decoration's
 * given as a \\let string's name, that string, the default and a use giving the input with a
 * default, and Undo of all five; each equal to a cold session, with plans kept and verified too. */
static bool string_inputs_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char original[] =
        "\\let(edition: \"Third edition\")\n"
        "\\artwork(tag, inputs: (legend: \"Methods\", note: string)){\\frame(t, x: 0in, y: 0in, "
        "width: 2in, height: 0.5in){\\legend: \\note}}\n"
        "\\paginate(r, width: 4in, height: 3in, decorations: [\\tag(note: \"Deco\")]){Text.}\n"
        "\\page(p, width: 4in, height: 3in){\\tag(x: 0.5in, y: 0.5in, note: \"One\")}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                  original, sizeof(original) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;

    /* Each found in the bytes as they stand before it. */
    static const struct
    {
        const char *find, *replace;
    } steps[] = {
        {"note: \"One\"", "note: \"One more\""},
        {"[\\tag(note: \"Deco\")", "[\\tag(note: edition)"},
        {"\"Third edition\"", "\"Fourth edition\""},
        {"legend: \"Methods\"", "legend: \"Results\""},
        {"y: 0.5in, note:", "y: 0.5in, legend: \"Ends\", note:"},
    };

    const size_t count = sizeof(steps) / sizeof(steps[0]);
    litryn_vector first = {0};
    for (size_t step = 0; step <= count + 1; ++step)
    {
        if (step >= 1 && step <= count)
        {
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
            const char *at = strstr((const char *)bytes, steps[step - 1].find);
            CHECK(at != NULL);
            const size_t from = (size_t)(at - (const char *)bytes);
            const litryn_editor_source_change change = {from, from + strlen(steps[step - 1].find),
                                                        steps[step - 1].replace,
                                                        strlen(steps[step - 1].replace)};
            litryn_editor_command c = {.sequence = ++sequence,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                       .changes = &change,
                                       .count = 1};
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        else if (step == count + 1)
        {
            for (size_t k = 0; k < count; ++k)
            {
                litryn_editor_command c = {.sequence = ++sequence,
                                           .revision = litryn_editor_session_state(s).revision,
                                           .kind = LITRYN_EDITOR_UNDO};
                CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
            }
        }
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
        test_allocator_state cold_memory = {0};
        litryn_editor_session *cold = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&cold_memory), 9, &policy,
                                                      (const char *)bytes, length, NULL, 0, NULL,
                                                      &cold) == LITRYN_OK);
        litryn_live_report cold_report;
        CHECK(litryn_editor_session_prepare(cold, &cold_report) == LITRYN_OK &&
              cold_report.phase == LITRYN_LIVE_READY);
        litryn_vector a = {0}, b = {0};
        CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 16 * 1024 * 1024,
                                          &a) == LITRYN_OK &&
              litryn_editor_session_facts(cold, cold_report.revision, cold_report.publication,
                                          16 * 1024 * 1024, &b) == LITRYN_OK);
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        litryn_vector_destroy(&b);
        litryn_editor_session_destroy(cold);
        CHECK(!cold_memory.live_count);
        if (step == 0)
        {
            first = a;
            continue;
        }
        /* Each edit reaches what is shown; Undo restores it. */
        const bool same = a.length == first.length && !memcmp(a.data, first.data, a.length);
        litryn_vector_destroy(&a);
        CHECK(same == (step == count + 1));
    }
    litryn_vector_destroy(&first);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts(reuse ? "PASS string inputs in an artwork frame's text, edited, kept and verified, equal "
                 "cold"
               : "PASS string inputs in an artwork frame's text, edited, equal cold");
    return true;
}

/* List inputs read as a drawn shape's and a frame's stroke dash (LANGUAGE §3): a use's list, a
 * decoration's given as a \\let list's name, that list, the default and a use's list removed, and
 * Undo of all five; each equal to a cold session, with plans kept and verified too. */
static bool list_inputs_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char original[] =
        "\\let(beat: [1pt, 1pt])\n"
        "\\artwork(rule, inputs: (pattern: [3pt, 2pt])){\\line(x: 0in, y: 0in, to: (x: 2in, y: "
        "0in), stroke: (width: 1pt, dash: pattern)) \\frame(t, x: 0in, y: 0.2in, width: 2in, "
        "height: "
        "0.5in, stroke: (paint: black, dash: pattern)){Tag}}\n"
        "\\paginate(r, width: 4in, height: 3in, decorations: [\\rule(pattern: [])]){Text.}\n"
        "\\page(p, width: 4in, height: 3in){\\rule(x: 0.5in, y: 0.5in, pattern: [4pt, 1pt])}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                  original, sizeof(original) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;

    /* Each found in the bytes as they stand before it. */
    static const struct
    {
        const char *find, *replace;
    } steps[] = {
        {"pattern: [4pt, 1pt]", "pattern: [6pt, 2pt]"},
        {"[\\rule(pattern: [])", "[\\rule(pattern: beat)"},
        {"beat: [1pt, 1pt]", "beat: [2pt, 2pt]"},
        {"inputs: (pattern: [3pt, 2pt])", "inputs: (pattern: [7pt, 2pt])"},
        {", pattern: [6pt, 2pt]", ""},
    };

    const size_t count = sizeof(steps) / sizeof(steps[0]);
    litryn_vector first = {0};
    for (size_t step = 0; step <= count + 1; ++step)
    {
        if (step >= 1 && step <= count)
        {
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
            const char *at = strstr((const char *)bytes, steps[step - 1].find);
            CHECK(at != NULL);
            const size_t from = (size_t)(at - (const char *)bytes);
            const litryn_editor_source_change change = {from, from + strlen(steps[step - 1].find),
                                                        steps[step - 1].replace,
                                                        strlen(steps[step - 1].replace)};
            litryn_editor_command c = {.sequence = ++sequence,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                       .changes = &change,
                                       .count = 1};
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        else if (step == count + 1)
        {
            for (size_t k = 0; k < count; ++k)
            {
                litryn_editor_command c = {.sequence = ++sequence,
                                           .revision = litryn_editor_session_state(s).revision,
                                           .kind = LITRYN_EDITOR_UNDO};
                CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
            }
        }
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
        test_allocator_state cold_memory = {0};
        litryn_editor_session *cold = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&cold_memory), 9, &policy,
                                                      (const char *)bytes, length, NULL, 0, NULL,
                                                      &cold) == LITRYN_OK);
        litryn_live_report cold_report;
        CHECK(litryn_editor_session_prepare(cold, &cold_report) == LITRYN_OK &&
              cold_report.phase == LITRYN_LIVE_READY);
        litryn_vector a = {0}, b = {0};
        CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 16 * 1024 * 1024,
                                          &a) == LITRYN_OK &&
              litryn_editor_session_facts(cold, cold_report.revision, cold_report.publication,
                                          16 * 1024 * 1024, &b) == LITRYN_OK);
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        litryn_vector_destroy(&b);
        litryn_editor_session_destroy(cold);
        CHECK(!cold_memory.live_count);
        if (step == 0)
        {
            first = a;
            continue;
        }
        /* Each edit reaches what is shown; Undo restores it. */
        const bool same = a.length == first.length && !memcmp(a.data, first.data, a.length);
        litryn_vector_destroy(&a);
        CHECK(same == (step == count + 1));
    }
    litryn_vector_destroy(&first);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts(reuse ? "PASS list inputs as stroke dashes, edited, kept and verified, equal cold"
               : "PASS list inputs as stroke dashes, edited, equal cold");
    return true;
}

/* Choice inputs read as a stroke's cap and end (LANGUAGE §3): a use's word, a decoration's,
 * another choice word, the default by reordering and a use's word removed, and Undo of all five;
 * each equal to a cold session, with plans kept and verified too. */
static bool choice_inputs_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char original[] =
        "\\artwork(rule, inputs: (ends: \\choice([butt, round, square]), head: \\choice([none, "
        "arrow]))){\\line(x: 0in, y: 0in, to: (x: 2in, y: 0in), stroke: (width: 4pt, cap: ends, "
        "end: head)) \\frame(t, x: 0in, y: 0.2in, width: 2in, height: 0.5in, stroke: (paint: "
        "black, width: 3pt, cap: ends)){Tag}}\n"
        "\\paginate(r, width: 4in, height: 3in, decorations: [\\rule(head: none)]){Text.}\n"
        "\\page(p, width: 4in, height: 3in){\\rule(x: 0.5in, y: 0.5in, ends: round)}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                  original, sizeof(original) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;

    /* Each found in the bytes as they stand before it. */
    static const struct
    {
        const char *find, *replace;
    } steps[] = {
        {"ends: round)", "ends: square)"},
        {"[\\rule(head: none)", "[\\rule(head: arrow)"},
        {"head: \\choice([none, arrow])", "head: \\choice([arrow, none])"},
        {"\\choice([butt, round, square])", "\\choice([round, butt, square])"},
        {", ends: square", ""},
    };

    const size_t count = sizeof(steps) / sizeof(steps[0]);
    litryn_vector first = {0};
    for (size_t step = 0; step <= count + 1; ++step)
    {
        if (step >= 1 && step <= count)
        {
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
            const char *at = strstr((const char *)bytes, steps[step - 1].find);
            CHECK(at != NULL);
            const size_t from = (size_t)(at - (const char *)bytes);
            const litryn_editor_source_change change = {from, from + strlen(steps[step - 1].find),
                                                        steps[step - 1].replace,
                                                        strlen(steps[step - 1].replace)};
            litryn_editor_command c = {.sequence = ++sequence,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                       .changes = &change,
                                       .count = 1};
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        else if (step == count + 1)
        {
            for (size_t k = 0; k < count; ++k)
            {
                litryn_editor_command c = {.sequence = ++sequence,
                                           .revision = litryn_editor_session_state(s).revision,
                                           .kind = LITRYN_EDITOR_UNDO};
                CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
            }
        }
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
        test_allocator_state cold_memory = {0};
        litryn_editor_session *cold = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&cold_memory), 9, &policy,
                                                      (const char *)bytes, length, NULL, 0, NULL,
                                                      &cold) == LITRYN_OK);
        litryn_live_report cold_report;
        CHECK(litryn_editor_session_prepare(cold, &cold_report) == LITRYN_OK &&
              cold_report.phase == LITRYN_LIVE_READY);
        litryn_vector a = {0}, b = {0};
        CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 16 * 1024 * 1024,
                                          &a) == LITRYN_OK &&
              litryn_editor_session_facts(cold, cold_report.revision, cold_report.publication,
                                          16 * 1024 * 1024, &b) == LITRYN_OK);
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        litryn_vector_destroy(&b);
        litryn_editor_session_destroy(cold);
        CHECK(!cold_memory.live_count);
        if (step == 0)
        {
            first = a;
            continue;
        }
        /* Each edit reaches what is shown; Undo restores it. */
        const bool same = a.length == first.length && !memcmp(a.data, first.data, a.length);
        litryn_vector_destroy(&a);
        CHECK(same == (step == count + 1));
    }
    litryn_vector_destroy(&first);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts(reuse ? "PASS choice inputs as stroke words, edited, kept and verified, equal cold"
               : "PASS choice inputs as stroke words, edited, equal cold");
    return true;
}

static bool side_choices_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char original[] =
        "\\artwork(mark, inputs: (side: \\choice([left, right, both]), tone: \\choice([black, "
        "white]))){\\rectangle(width: 0.8in, height: 0.6in, fill: tone, stroke: (paint: black, "
        "width: 1pt), wrap: bounds, wrap-side: side)}\n"
        "\\page(p, width: 4in, height: 4in){\\frame(f, x: 0.25in, y: 0.25in, width: 3.5in, "
        "height: 3.5in){The tide reached the outer wall at six, and the harbour lights came on "
        "one by one along the quay while the boats turned on their moorings, and the tide went "
        "out again before the morning.} \\mark(x: 1.4in, y: 0.6in, side: right)}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                  original, sizeof(original) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;

    /* Each found in the bytes as they stand before it. */
    static const struct
    {
        const char *find, *replace;
    } steps[] = {
        {"side: right)", "side: both)"},
        {"\\choice([left, right, both])", "\\choice([both, left, right])"},
        {"\\choice([black, white])", "\\choice([white, black])"},
        {", side: both", ""},
    };

    const size_t count = sizeof(steps) / sizeof(steps[0]);
    litryn_vector first = {0};
    for (size_t step = 0; step <= count + 1; ++step)
    {
        if (step >= 1 && step <= count)
        {
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
            const char *at = strstr((const char *)bytes, steps[step - 1].find);
            CHECK(at != NULL);
            const size_t from = (size_t)(at - (const char *)bytes);
            const litryn_editor_source_change change = {from, from + strlen(steps[step - 1].find),
                                                        steps[step - 1].replace,
                                                        strlen(steps[step - 1].replace)};
            litryn_editor_command c = {.sequence = ++sequence,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                       .changes = &change,
                                       .count = 1};
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        else if (step == count + 1)
        {
            for (size_t k = 0; k < count; ++k)
            {
                litryn_editor_command c = {.sequence = ++sequence,
                                           .revision = litryn_editor_session_state(s).revision,
                                           .kind = LITRYN_EDITOR_UNDO};
                CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
            }
        }
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
        test_allocator_state cold_memory = {0};
        litryn_editor_session *cold = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&cold_memory), 9, &policy,
                                                      (const char *)bytes, length, NULL, 0, NULL,
                                                      &cold) == LITRYN_OK);
        litryn_live_report cold_report;
        CHECK(litryn_editor_session_prepare(cold, &cold_report) == LITRYN_OK &&
              cold_report.phase == LITRYN_LIVE_READY);
        litryn_vector a = {0}, b = {0};
        CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 16 * 1024 * 1024,
                                          &a) == LITRYN_OK &&
              litryn_editor_session_facts(cold, cold_report.revision, cold_report.publication,
                                          16 * 1024 * 1024, &b) == LITRYN_OK);
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        litryn_vector_destroy(&b);
        litryn_editor_session_destroy(cold);
        CHECK(!cold_memory.live_count);
        if (step == 0)
        {
            first = a;
            continue;
        }
        /* Each edit reaches what is shown; Undo restores it. */
        const bool same = a.length == first.length && !memcmp(a.data, first.data, a.length);
        litryn_vector_destroy(&a);
        CHECK(same == (step == count + 1));
    }
    litryn_vector_destroy(&first);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts(reuse ? "PASS choice inputs as a wrap's side and a fill, edited, kept and verified, equal "
                 "cold"
               : "PASS choice inputs as a wrap's side and a fill, edited, equal cold");
    return true;
}

/* Angle and percentage inputs (LANGUAGE §12 "Inputs"): a use's turn changed, an opacity given,
 * the second use giving the same values (one instance for both), the skew's default and the
 * turn's changed, the first use's values removed, and six Undo steps: each equal to cold, with
 * plans kept and verified too. */
static bool group_state_inputs_equal_cold(bool reuse)
{
    session_native.reuse_plans = reuse;
    session_native.verify_pages = reuse;
    static const char original[] =
        "\\artwork(flag, inputs: (turn: 0deg, fade: 100%, lean: 0deg)){\\group(x: 0.2in, y: "
        "0.2in, rotation: turn, opacity: fade, skew: lean, wrap: bounds){\\rectangle(width: "
        "0.8in, height: 0.6in, fill: black) \\frame(x: 0.1in, y: 0.1in, width: 0.6in, height: "
        "0.45in){Tag}}}\n"
        "\\page(p, width: 4in, height: 4in){\\frame(f, x: 0.25in, y: 0.25in, width: 3.5in, "
        "height: 3.5in){The tide reached the outer wall at six, and the harbour lights came on "
        "one by one along the quay while the boats turned on their moorings, and the tide went "
        "out again before the morning.} \\flag(x: 1.4in, y: 0.6in, turn: 20deg) \\flag(x: "
        "0.6in, y: 2.4in)}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                  original, sizeof(original) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;

    /* Each found in the bytes as they stand before it. */
    static const struct
    {
        const char *find, *replace;
    } steps[] = {
        {"turn: 20deg)", "turn: 45deg)"},
        {"turn: 45deg)", "turn: 45deg, fade: 50%)"},
        {"y: 2.4in)", "y: 2.4in, turn: 45deg, fade: 50%)"},
        {"lean: 0deg)", "lean: 15deg)"},
        {"turn: 0deg,", "turn: 10deg,"},
        {", turn: 45deg, fade: 50%", ""},
    };

    const size_t count = sizeof(steps) / sizeof(steps[0]);
    litryn_vector first = {0};
    for (size_t step = 0; step <= count + 1; ++step)
    {
        if (step >= 1 && step <= count)
        {
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
            const char *at = strstr((const char *)bytes, steps[step - 1].find);
            CHECK(at != NULL);
            const size_t from = (size_t)(at - (const char *)bytes);
            const litryn_editor_source_change change = {from, from + strlen(steps[step - 1].find),
                                                        steps[step - 1].replace,
                                                        strlen(steps[step - 1].replace)};
            litryn_editor_command c = {.sequence = ++sequence,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                       .changes = &change,
                                       .count = 1};
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        else if (step == count + 1)
        {
            for (size_t k = 0; k < count; ++k)
            {
                litryn_editor_command c = {.sequence = ++sequence,
                                           .revision = litryn_editor_session_state(s).revision,
                                           .kind = LITRYN_EDITOR_UNDO};
                CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
            }
        }
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
        test_allocator_state cold_memory = {0};
        litryn_editor_session *cold = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&cold_memory), 9, &policy,
                                                      (const char *)bytes, length, NULL, 0, NULL,
                                                      &cold) == LITRYN_OK);
        litryn_live_report cold_report;
        CHECK(litryn_editor_session_prepare(cold, &cold_report) == LITRYN_OK &&
              cold_report.phase == LITRYN_LIVE_READY);
        litryn_vector a = {0}, b = {0};
        CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 16 * 1024 * 1024,
                                          &a) == LITRYN_OK &&
              litryn_editor_session_facts(cold, cold_report.revision, cold_report.publication,
                                          16 * 1024 * 1024, &b) == LITRYN_OK);
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        litryn_vector_destroy(&b);
        litryn_editor_session_destroy(cold);
        CHECK(!cold_memory.live_count);
        if (step == 0)
        {
            first = a;
            continue;
        }
        /* Each edit reaches what is shown; Undo restores it. */
        const bool same = a.length == first.length && !memcmp(a.data, first.data, a.length);
        litryn_vector_destroy(&a);
        CHECK(same == (step == count + 1));
    }
    litryn_vector_destroy(&first);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    session_native.reuse_plans = false;
    session_native.verify_pages = false;
    puts(reuse ? "PASS angle and percentage inputs as a group's turn and opacity, edited, kept and "
                 "verified, equal cold"
               : "PASS angle and percentage inputs as a group's turn and opacity, edited, equal "
                 "cold");
    return true;
}

static bool session_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(word_names_equal_cold(false));
    SESSION_CASE(word_names_equal_cold(true));
    SESSION_CASE(artwork_frame_style_equal_cold(false));
    SESSION_CASE(artwork_frame_style_equal_cold(true));
    SESSION_CASE(text_body_equal_cold(false));
    SESSION_CASE(text_body_equal_cold(true));
    SESSION_CASE(text_inputs_equal_cold(false));
    SESSION_CASE(text_inputs_equal_cold(true));
    SESSION_CASE(repeated_text_objects_equal_cold(0));
    SESSION_CASE(repeated_text_objects_equal_cold(1));
    SESSION_CASE(repeated_text_objects_equal_cold(2));
    SESSION_CASE(frame_paint_inputs_equal_cold(false));
    SESSION_CASE(frame_paint_inputs_equal_cold(true));
    SESSION_CASE(string_inputs_equal_cold(false));
    SESSION_CASE(string_inputs_equal_cold(true));
    SESSION_CASE(list_inputs_equal_cold(false));
    SESSION_CASE(list_inputs_equal_cold(true));
    SESSION_CASE(choice_inputs_equal_cold(false));
    SESSION_CASE(choice_inputs_equal_cold(true));
    SESSION_CASE(artwork_text_in_text_equal_cold(false));
    SESSION_CASE(artwork_text_in_text_equal_cold(true));
    SESSION_CASE(valued_choices_equal_cold(false));
    SESSION_CASE(valued_choices_equal_cold(true));
    SESSION_CASE(side_choices_equal_cold(false));
    SESSION_CASE(side_choices_equal_cold(true));
    SESSION_CASE(group_state_inputs_equal_cold(false));
    SESSION_CASE(group_state_inputs_equal_cold(true));
    return passed;
}

#undef SESSION_CASE

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    if (argc == 2 && !strcmp(argv[1], "--artwork-inputs"))
    {
        /* An artwork's inputs read in its frames, as the full run also runs them. */
        const bool passed =
            frame_paint_inputs_equal_cold(false) && frame_paint_inputs_equal_cold(true) &&
            string_inputs_equal_cold(false) && string_inputs_equal_cold(true) &&
            list_inputs_equal_cold(false) && list_inputs_equal_cold(true) &&
            choice_inputs_equal_cold(false) && choice_inputs_equal_cold(true) &&
            artwork_text_in_text_equal_cold(false) && artwork_text_in_text_equal_cold(true) &&
            valued_choices_equal_cold(false) && valued_choices_equal_cold(true) &&
            side_choices_equal_cold(false) && side_choices_equal_cold(true) &&
            group_state_inputs_equal_cold(false) && group_state_inputs_equal_cold(true);
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    return run_case_lists(argc, argv, session_cases, NULL, &fonts);
}
