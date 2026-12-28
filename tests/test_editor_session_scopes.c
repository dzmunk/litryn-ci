/* The paragraph controls on headings, list items, captions, cells and rows. */
#include "test_editor_session.h"

/* A heading's own composition from the paragraph controls (LANGUAGE §6 step 1): at the top of
 * a text and inside a \block, the controls write the field among the heading's own options
 * (spaced as they are, after its id), a second field beside it and Reset removing each; the
 * nested heading's own value wins over its block's. Each step equals a cold compile, with and
 * without plan reuse and its verification; Undo restores the exact bytes. */
static bool heading_composition_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style: basic)\n"
        "\\paginate(t,width:3.2in,height:6in,margin:0.4in){\\heading(level: 1){A top heading}\n\n"
        "Body.\n\n"
        "\\block(composer:line){\\heading{A nested heading}\n\nInner.}\n\n"
        "\\block(space-before: 6pt){Spaced.}\n\n"
        "\\heading(method, level: 2){Method}\n\n\\heading(aims){Aims}}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2321 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        litryn_vector plain;
        CHECK(proof_of(session, &plain));
        size_t sequence = 1;

        /* Logical offsets (a paragraph break takes none): "A top heading" 0 to 13, "A nested
         * heading" 18 to 34, "Spaced." 40 to 47, the headings with ids 47 to 53 and 53 to 57; a
         * selection inside each (the controls take the whole paragraph). */
        static const struct
        {
            size_t from, to;
            const char *own;  /* The heading's options after the field is set. */
            const char *both; /* And after alignment beside it. */
        } headings[] = {{0, 13, "\\heading(composer: line, level: 1){A top",
                         "\\heading(align: center, composer: line, level: 1){A top"},
                        {18, 34, "\\heading(composer: paragraph){A nested",
                         "\\heading(align: center, composer: paragraph){A nested"},
                        {40, 47, "\\block(composer: line, space-before: 6pt){Spaced",
                         "\\block(align: center, composer: line, space-before: 6pt){Spaced"},
                        {47, 53, "\\heading(method, composer: line, level: 2){Method",
                         "\\heading(method, align: center, composer: line, level: 2){Method"},
                        {53, 57, "\\heading(aims, composer: line){Aims",
                         "\\heading(aims, align: center, composer: line){Aims"}};

        for (size_t h = 0; h < 5; ++h)
        {
            const long composer = h == 1 ? LITRYN_COMPOSER_PARAGRAPH : LITRYN_COMPOSER_LINE;
            litryn_editor_composition_state state;
            for (unsigned step = 0; step < 4; ++step)
            {
                litryn_live_edit_target a, b;
                CHECK(stop_target(session, headings[h].from + 1, false, &a) &&
                      stop_target(session, headings[h].to - 1, true, &b));
                a.focus = b.anchor;
                const bool align = step == 1 || step == 2;
                const litryn_editor_command c = {
                    .sequence = sequence++,
                    .revision = litryn_editor_session_state(session).revision,
                    .kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
                    .target = a,
                    .format_visual = true,
                    .composition_field =
                        align ? LITRYN_COMPOSITION_ALIGNMENT : LITRYN_COMPOSITION_COMPOSER,
                    .composition_amount = align ? 2 /* center */ : composer,
                    .composition_inherit = step >= 2};
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
                if (receipt.status != LITRYN_OK || !receipt.update.committed)
                {
                    fprintf(stderr, "heading %zu step %u: status %d reason %d\n", h, step,
                            (int)receipt.status, (int)receipt.format.reason);
                }
                CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
                size_t length = 0;
                const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
                if (step < 3 && !strstr(bytes, step == 1 ? headings[h].both : headings[h].own))
                {
                    fprintf(stderr, "%s\n", bytes);
                }
                CHECK(step != 0 || strstr(bytes, headings[h].own));
                CHECK(step != 1 || strstr(bytes, headings[h].both));
                CHECK(step != 2 || strstr(bytes, headings[h].own));
                litryn_vector after;
                CHECK(proof_of(session, &after));
                /* A centred heading paints differently; the composer alone need not on so short
                 * a heading, so only the steps' settings say it. */
                CHECK(step == 1   ? !same_proof(&after, &plain)
                      : step == 3 ? same_proof(&after, &plain)
                                  : true);
                litryn_vector_destroy(&after);
                CHECK(stop_target(session, headings[h].from, false, &a));
                CHECK(litryn_editor_session_paragraph_settings(session, a, &state) == LITRYN_OK);
                CHECK((state.scopes[LITRYN_COMPOSITION_COMPOSER] ==
                       LITRYN_COMPOSITION_LOCAL_SCOPE) == (step < 3));
                CHECK(step >= 3 || state.spec.composer == (litryn_composer)composer);
            }
            CHECK(bytes_are(session, source));
        }
        /* Undo every step back to the source. */
        litryn_live_report report;
        for (unsigned i = 0; i < 20; ++i)
        {
            CHECK(undo_step(session, sequence++, false, &report));
        }
        CHECK(bytes_are(session, source));
        litryn_vector back;
        CHECK(proof_of(session, &back));
        CHECK(same_proof(&back, &plain));
        litryn_vector_destroy(&back);
        litryn_vector_destroy(&plain);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    session_native = saved;
    puts("PASS the paragraph controls set and reset a heading's own composition, at the top and "
         "nested, and a block's beside its other options, equal to cold; Undo exact");
    return true;
}

/* A list item's and a caption's own composition and paragraph style from the paragraph controls
 * (LANGUAGE §6 step 1): an item at a list's top, nested in an item, in a \block and written in
 * a Lua-made block, a figure's caption after and before its picture, a table's caption, and a
 * numbered heading (its number, like a caption's label, takes no caret). The controls write the
 * field among the element's own options (spaced as they are), a second field beside it and Reset
 * removing each; a paragraph style is the element's own `style:` option. An item a script made
 * around forwarded text has no scope of its own and refuses. Each step equals a cold trusted
 * compile, with and without plan reuse and its verification; Undo restores the exact bytes. */
static bool item_caption_composition_editing(void)
{
    enum
    {
        COUNTED = 117
    };

    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style: basic)\n"
        "\\style(lead,hyphenate:false)\n"
        "\\style(note,hyphenate:true)\n"
        "\\style(for: \\heading(level: 1), numbering: \"{1}.\")\n"
        "\\artwork(chart){\\rectangle(x: 0in, y: 0in, width: 1in, height: 0.5in, fill: (r: 40, g: "
        "70, b: 120))}\n"
        "\\command(boxed, takes: blocks, returns: blocks){ return doc.block({align='justify', "
        "body=doc.forward(body)}) }\n"
        "\\command(made, takes: inline, returns: blocks){ return doc.list{body = {doc.item{body = "
        "doc.forward(body)}}} }\n"
        "\\paginate(t,width:3.2in,height:9in,margin:0.4in){\\heading(level: 1){Numbered}\n\n"
        "\\list{\\item{One}\\item{Outer \\list{\\item(space-before: 2pt){Inner}}}}\n\n"
        "\\block(align: center){\\list{\\item(style: note){Blocked}}}\n\n"
        "\\figure{\\group(width: 1in, height: 0.5in){\\chart}\\caption{Below}}\n\n"
        "\\figure{\\caption(space-before: 2pt){Above}\\group(width: 1in, height: "
        "0.5in){\\chart}}\n\n"
        "\\table{\\caption{Tabled}\\row{a | b}}\n\n"
        "\\boxed{\\list{\\item{Forwarded}}}\n\n"
        "\\made{Made item}\n\n"
        "\\list(kind: numbered){\\item{Counted}}}\n";

    /* Logical offsets of each paragraph's first stop (a heading's number, a list's markers and a
     * caption's label take none). */
    static const struct
    {
        size_t at;
        const char *own;    /* The element after its composer is set. */
        const char *both;   /* And after alignment beside it. */
        const char *styled; /* After the paragraph style `lead` (NULL: not tried). */
    } elements[] = {
        {3, "\\heading(composer: line, level: 1){Numbered",
         "\\heading(align: center, composer: line, level: 1){Numbered", NULL},
        {14, "\\item(composer: line){One}", "\\item(align: center, composer: line){One}",
         "\\item(style: lead){One}"},
        {20, "\\item{\\block(composer: line){Outer} \\list{",
         "\\item{\\block(align: center, composer: line){Outer} \\list{", NULL},
        {28, "\\item(composer: line, space-before: 2pt){Inner}",
         "\\item(align: center, composer: line, space-before: 2pt){Inner}",
         "\\item(style: lead, space-before: 2pt){Inner}"},
        {36, "\\item(composer: line, style: note){Blocked}",
         "\\item(align: center, composer: line, style: note){Blocked}",
         "\\item(style: lead){Blocked}"},
        {53, "\\caption(composer: line){Below}", "\\caption(align: center, composer: line){Below}",
         "\\caption(style: lead){Below}"},
        {68, "\\caption(composer: line, space-before: 2pt){Above}",
         "\\caption(align: center, composer: line, space-before: 2pt){Above}",
         "\\caption(style: lead, space-before: 2pt){Above}"},
        {82, "\\caption(composer: line){Tabled}",
         "\\caption(align: center, composer: line){Tabled}", NULL},
        {93, "\\item(composer: line){Forwarded}",
         "\\item(align: center, composer: line){Forwarded}", "\\item(style: lead){Forwarded}"},
        {COUNTED, "\\item(composer: line){Counted}",
         "\\item(align: center, composer: line){Counted}", "\\item(style: lead){Counted}"}};

    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2361 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        size_t sequence = 1;
        litryn_editor_receipt receipt;
        {
            const litryn_editor_command c = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_TRUST};
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && litryn_editor_session_trusted(session));
        }
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        CHECK(same_as_cold(session, true, &report));
        size_t steps = 0;
        for (size_t e = 0; e < sizeof(elements) / sizeof(*elements); ++e)
        {
            litryn_editor_composition_state state;
            for (unsigned step = 0; step < 5; ++step)
            {
                litryn_live_edit_target at;
                CHECK(stop_target(session, elements[e].at, false, &at));
                const bool align = step == 1 || step == 2;
                const bool styled = step == 4;
                if (styled && !elements[e].styled)
                {
                    continue;
                }
                const litryn_editor_command c = {
                    .sequence = sequence++,
                    .revision = litryn_editor_session_state(session).revision,
                    .kind = styled ? LITRYN_EDITOR_PARAGRAPH_STYLE
                                   : LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
                    .target = at,
                    .format_visual = true,
                    .style = "lead",
                    .composition_field =
                        align ? LITRYN_COMPOSITION_ALIGNMENT : LITRYN_COMPOSITION_COMPOSER,
                    .composition_amount = align ? 2 /* center */ : LITRYN_COMPOSER_LINE,
                    .composition_inherit = step == 2 || step == 3};
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
                size_t length = 0;
                const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
                const char *expected = step == 1   ? elements[e].both
                                       : step == 4 ? elements[e].styled
                                       : step == 3 ? NULL
                                                   : elements[e].own;
                if (receipt.status != LITRYN_OK || !receipt.update.committed ||
                    (expected && !strstr(bytes, expected)))
                {
                    fprintf(stderr, "element %zu step %u: status %d reason %d\n%s\n", e, step,
                            (int)receipt.status, (int)receipt.format.reason, bytes);
                }
                CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
                CHECK(!expected || strstr(bytes, expected));
                ++steps;
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.status == LITRYN_OK);
                CHECK(same_as_cold(session, true, &report));
                CHECK(stop_target(session, elements[e].at, false, &at));
                CHECK(litryn_editor_session_paragraph_settings(session, at, &state) == LITRYN_OK);
                if (step < 4)
                {
                    CHECK((state.scopes[LITRYN_COMPOSITION_COMPOSER] ==
                           LITRYN_COMPOSITION_LOCAL_SCOPE) == (step < 3));
                    CHECK(step >= 3 || state.spec.composer == LITRYN_COMPOSER_LINE);
                    CHECK(step != 1 || (state.scopes[LITRYN_COMPOSITION_ALIGNMENT] ==
                                            LITRYN_COMPOSITION_LOCAL_SCOPE &&
                                        litryn_composition_value(
                                            &state.spec, LITRYN_COMPOSITION_ALIGNMENT) == 2));
                }
                else
                {
                    /* The style's hyphenation, from the paragraph style scope. */
                    CHECK(!state.spec.hyphenation && state.scopes[LITRYN_COMPOSITION_HYPHENATION] ==
                                                         LITRYN_COMPOSITION_PARAGRAPH_SCOPE);
                }
                if (step == 3)
                {
                    CHECK(bytes_are(session, source));
                }
                if (step == 4)
                {
                    /* Undo takes the style off again, so the next element starts from the
                     * source. */
                    const litryn_editor_command u = {
                        .sequence = sequence++,
                        .revision = litryn_editor_session_state(session).revision,
                        .kind = LITRYN_EDITOR_UNDO};
                    CHECK(litryn_editor_session_execute(session, &u, &receipt) == LITRYN_OK &&
                          receipt.status == LITRYN_OK && receipt.update.committed);
                    CHECK(bytes_are(session, source));
                    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                          report.status == LITRYN_OK);
                    CHECK(same_as_cold(session, true, &report));
                    --steps;
                }
            }
        }
        /* The item a script made around forwarded text refuses; nothing changes. */
        {
            litryn_live_edit_target at;
            CHECK(stop_target(session, 106, false, &at));
            for (unsigned styled = 0; styled < 2; ++styled)
            {
                const litryn_editor_command c = {
                    .sequence = sequence++,
                    .revision = litryn_editor_session_state(session).revision,
                    .kind = styled ? LITRYN_EDITOR_PARAGRAPH_STYLE
                                   : LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
                    .target = at,
                    .format_visual = true,
                    .style = "lead",
                    .composition_field = LITRYN_COMPOSITION_COMPOSER,
                    .composition_amount = LITRYN_COMPOSER_LINE};
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                      receipt.status != LITRYN_OK && !receipt.update.committed);
            }
        }
        /* Undo every step back to the source, each equal to cold. */
        for (size_t i = 0; i < steps; ++i)
        {
            const litryn_editor_command c = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
        }
        CHECK(bytes_are(session, source));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        CHECK(same_as_cold(session, true, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    session_native = saved;
    /* A paragraph among others in an item takes a \block of its own there: the item's options
     * are all of theirs, as a \block's are. One a command opens and closes with text of its own
     * (`Note: Noted end`) is written round from its call's start to its end. */
    {
        static const char made[] =
            "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
            "\\document(style: basic)\n"
            "\\style(lead,hyphenate:false)\n"
            "\\command(note, takes: inline, returns: inline){ return doc.content{'Note: ', "
            "doc.forward(body), ' end'} }\n"
            "\\paginate(t,width:3.2in,height:9in,margin:0.4in){\\list{\\item{Aa\n\nBb}}\n\n"
            "\\note{Noted}\n\nAfter.}\n";
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2363, &policy,
                                                      made, sizeof(made) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_editor_receipt receipt;
        const litryn_editor_command trust = {.sequence = 1,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_TRUST};
        CHECK(litryn_editor_session_execute(session, &trust, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        size_t sequence = 2;

        /* Logical offsets: the item's first paragraph (after its marker), its second, the noted
         * text, and the plain paragraph after them; what each is written as, composed and styled.
         */
        static const struct
        {
            size_t at;
            const char *written[2];
        } places[] = {
            {3, {"\\item{\\block(composer: line){Aa}\n\nBb}", "\\item{\\block(lead){Aa}\n\nBb}"}},
            {6, {"\\item{Aa\n\n\\block(composer: line){Bb}}", "\\item{Aa\n\n\\block(lead){Bb}}"}},
            {13, {"\\block(composer: line){\\note{Noted}}", "\\block(lead){\\note{Noted}}"}},
            {22, {"\\block(composer: line){After.}", "\\block(lead){After.}"}}};

        for (size_t k = 0; k < sizeof(places) / sizeof(*places); ++k)
        {
            for (unsigned styled = 0; styled < 2; ++styled)
            {
                litryn_live_edit_target t;
                CHECK(stop_target(session, places[k].at, false, &t));
                const litryn_editor_command c = {
                    .sequence = sequence++,
                    .revision = litryn_editor_session_state(session).revision,
                    .kind = styled ? LITRYN_EDITOR_PARAGRAPH_STYLE
                                   : LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
                    .target = t,
                    .format_visual = true,
                    .style = "lead",
                    .composition_field = LITRYN_COMPOSITION_COMPOSER,
                    .composition_amount = LITRYN_COMPOSER_LINE};
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
                const char *written = places[k].written[styled];
                CHECK(receipt.status == LITRYN_OK && receipt.update.committed &&
                      session_holds(session, written));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.status == LITRYN_OK);
                CHECK(same_as_cold(session, true, &report));
                const litryn_editor_command u = {.sequence = sequence++,
                                                 .revision =
                                                     litryn_editor_session_state(session).revision,
                                                 .kind = LITRYN_EDITOR_UNDO};
                CHECK(litryn_editor_session_execute(session, &u, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && bytes_are(session, made));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.status == LITRYN_OK);
            }
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS the paragraph controls set and reset a list item's and a caption's own composition "
         "and paragraph style (nested, in a block, in a Lua-made block, a numbered heading too), "
         "one of two paragraphs of an item its own block, a made item and a script's text round "
         "forwarded text refused; equal to cold; Undo exact");
    return true;
}

/* A table cell's own composition and paragraph style from the paragraph controls (LANGUAGE §6
 * step 1, §8 "a cell that is exactly one \cell(…){…} takes options"): a written cell, one with
 * other options (a span, a fill), one with its own `style:`, in a header row, in a \block and in a
 * Lua-made block. The controls write the field among the cell's own options (spaced as they
 * are), a second field beside it and Reset removing each; a paragraph style is the cell's own
 * `style:` option. A bare cell (its row's text between `|`s) is written as the one \cell holding
 * its text, `\cell(composer:line){Aa}`, and a Reset leaves that \cell, which reads as the bare cell
 * did. A cell holding two paragraphs refuses (its options are both's, as an item's are). Each
 * step equals a cold trusted compile, with and without plan reuse and its verification; Undo
 * restores the exact bytes. */
static bool cell_composition_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style: basic)\n"
        "\\style(lead,hyphenate:false)\n"
        "\\style(note,hyphenate:true)\n"
        "\\command(boxed, takes: blocks, returns: blocks){ return doc.block({align='justify', "
        "body=doc.forward(body)}) }\n"
        "\\paginate(t,width:3.2in,height:9in,margin:0.4in){\\table(header-rows: 1){\\row{Aa | "
        "\\cell{Bb}}\n\\row{\\cell(span: 2){Cc}}}\n\n"
        "\\block(align: center){\\table{\\row{\\cell(style: note){Dd} | Ee}}}\n\n"
        "\\boxed{\\table{\\row{Ff | \\cell(fill: (r: 1, g: 2, b: 3)){Gg}}}}\n\n"
        "\\table{\\row{\\cell{Hh\n\nIi} | Jj}}\n\n"
        "\\table{\\row{Kk | Ll}}}\n";

    /* Logical offsets of each cell's first stop. */
    static const struct
    {
        size_t at;
        const char *own;    /* The cell after its composer is set. */
        const char *both;   /* And after alignment beside it. */
        const char *reset;  /* After both are reset. */
        const char *styled; /* After the paragraph style `lead`. */
    } elements[] = {{2, "\\cell(composer: line){Bb}", "\\cell(align: center, composer: line){Bb}",
                     "\\cell{Bb}", "\\cell(style: lead){Bb}"},
                    {4, "\\cell(composer: line, span: 2){Cc}",
                     "\\cell(align: center, composer: line, span: 2){Cc}", "\\cell(span: 2){Cc}",
                     "\\cell(style: lead, span: 2){Cc}"},
                    {6, "\\cell(composer: line, style: note){Dd}",
                     "\\cell(align: center, composer: line, style: note){Dd}",
                     "\\cell(style: note){Dd}", "\\cell(style: lead){Dd}"},
                    {12, "\\cell(composer: line, fill: (r: 1, g: 2, b: 3)){Gg}",
                     "\\cell(align: center, composer: line, fill: (r: 1, g: 2, b: 3)){Gg}",
                     "\\cell(fill: (r: 1, g: 2, b: 3)){Gg}",
                     "\\cell(style: lead, fill: (r: 1, g: 2, b: 3)){Gg}"},
                    /* Bare cells: at the header row's start, in a \\block, in a Lua-made block,
                     * beside a written cell of two paragraphs. */
                    {0, "\\cell(composer: line){Aa}", "\\cell(align: center, composer: line){Aa}",
                     "\\cell{Aa}", "\\cell(style: lead){Aa}"},
                    {8, "\\cell(composer: line){Ee}", "\\cell(align: center, composer: line){Ee}",
                     "\\cell{Ee}", "\\cell(style: lead){Ee}"},
                    {10, "\\cell(composer: line){Ff}", "\\cell(align: center, composer: line){Ff}",
                     "\\cell{Ff}", "\\cell(style: lead){Ff}"},
                    {18, "\\cell(composer: line){Jj}", "\\cell(align: center, composer: line){Jj}",
                     "\\cell{Jj}", "\\cell(style: lead){Jj}"}};

    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2365 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        size_t sequence = 1;
        litryn_editor_receipt receipt;
        {
            const litryn_editor_command c = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_TRUST};
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && litryn_editor_session_trusted(session));
        }
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        CHECK(same_as_cold(session, true, &report));
        size_t steps = 0;
        for (size_t e = 0; e < sizeof(elements) / sizeof(*elements); ++e)
        {
            litryn_editor_composition_state state;
            size_t length = 0;
            const char *bytes;
            {
                /* Read as written first: a bare cell's paragraph stands in its row's scope. */
                litryn_live_edit_target at;
                CHECK(stop_target(session, elements[e].at, false, &at));
                CHECK(litryn_editor_session_paragraph_settings(session, at, &state) == LITRYN_OK);
                CHECK(state.scopes[LITRYN_COMPOSITION_COMPOSER] != LITRYN_COMPOSITION_LOCAL_SCOPE);
            }
            for (unsigned step = 0; step < 5; ++step)
            {
                litryn_live_edit_target at;
                CHECK(stop_target(session, elements[e].at, false, &at));
                const bool align = step == 1 || step == 2;
                const bool styled = step == 4;
                const litryn_editor_command c = {
                    .sequence = sequence++,
                    .revision = litryn_editor_session_state(session).revision,
                    .kind = styled ? LITRYN_EDITOR_PARAGRAPH_STYLE
                                   : LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
                    .target = at,
                    .format_visual = true,
                    .style = "lead",
                    .composition_field =
                        align ? LITRYN_COMPOSITION_ALIGNMENT : LITRYN_COMPOSITION_COMPOSER,
                    .composition_amount = align ? 2 /* center */ : LITRYN_COMPOSER_LINE,
                    .composition_inherit = step == 2 || step == 3};
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
                bytes = (const char *)litryn_editor_session_bytes(session, &length);
                const char *expected = step == 1   ? elements[e].both
                                       : step == 4 ? elements[e].styled
                                       : step == 3 ? elements[e].reset
                                                   : elements[e].own;
                if (receipt.status != LITRYN_OK || !receipt.update.committed ||
                    !strstr(bytes, expected))
                {
                    fprintf(stderr, "cell %zu step %u: status %d reason %d\n%s\n", e, step,
                            (int)receipt.status, (int)receipt.format.reason, bytes);
                }
                CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
                CHECK(strstr(bytes, expected));
                ++steps;
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
                if (report.status != LITRYN_OK)
                {
                    fprintf(stderr, "cell %zu step %u: prepare %d at %zu+%zu: %s\n", e, step,
                            (int)report.status, report.document.origin.start,
                            report.document.origin.length, report.document.diagnostic);
                }
                CHECK(report.status == LITRYN_OK);
                CHECK(same_as_cold(session, true, &report));
                CHECK(stop_target(session, elements[e].at, false, &at));
                CHECK(litryn_editor_session_paragraph_settings(session, at, &state) == LITRYN_OK);
                if (step < 4)
                {
                    CHECK((state.scopes[LITRYN_COMPOSITION_COMPOSER] ==
                           LITRYN_COMPOSITION_LOCAL_SCOPE) == (step < 3));
                    CHECK(step >= 3 || state.spec.composer == LITRYN_COMPOSER_LINE);
                    CHECK(step != 1 || (state.scopes[LITRYN_COMPOSITION_ALIGNMENT] ==
                                            LITRYN_COMPOSITION_LOCAL_SCOPE &&
                                        litryn_composition_value(
                                            &state.spec, LITRYN_COMPOSITION_ALIGNMENT) == 2));
                }
                else
                {
                    /* The style's hyphenation, from the paragraph style scope. */
                    CHECK(!state.spec.hyphenation && state.scopes[LITRYN_COMPOSITION_HYPHENATION] ==
                                                         LITRYN_COMPOSITION_PARAGRAPH_SCOPE);
                    /* Undo takes the style off again, so the next cell starts from the bytes
                     * before it. */
                    const litryn_editor_command u = {
                        .sequence = sequence++,
                        .revision = litryn_editor_session_state(session).revision,
                        .kind = LITRYN_EDITOR_UNDO};
                    CHECK(litryn_editor_session_execute(session, &u, &receipt) == LITRYN_OK &&
                          receipt.status == LITRYN_OK && receipt.update.committed);
                    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                          report.status == LITRYN_OK);
                    CHECK(same_as_cold(session, true, &report));
                    --steps;
                }
            }
        }
        /* A bare cell's paragraph style, and the last cell's composition, each written as the
         * \\cell holding its text; each equal to cold, then undone. */
        {
            static const struct
            {
                size_t at;
                bool styled;
                const char *expected;
            } bare[] = {{20, true, "\\row{\\cell(style: lead){Kk} | Ll}"},
                        {22, false, "\\row{Kk | \\cell(composer: line){Ll}}"}};

            for (size_t k = 0; k < sizeof(bare) / sizeof(*bare); ++k)
            {
                litryn_live_edit_target at;
                CHECK(stop_target(session, bare[k].at, false, &at));
                const litryn_editor_command c = {
                    .sequence = sequence++,
                    .revision = litryn_editor_session_state(session).revision,
                    .kind = bare[k].styled ? LITRYN_EDITOR_PARAGRAPH_STYLE
                                           : LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
                    .target = at,
                    .format_visual = true,
                    .style = "lead",
                    .composition_field = LITRYN_COMPOSITION_COMPOSER,
                    .composition_amount = LITRYN_COMPOSER_LINE};
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
                if (receipt.status != LITRYN_OK || !receipt.update.committed)
                {
                    fprintf(stderr, "bare %zu: status %d reason %d\n", k, (int)receipt.status,
                            (int)receipt.format.reason);
                }
                CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
                CHECK(session_holds(session, bare[k].expected));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.status == LITRYN_OK);
                CHECK(same_as_cold(session, true, &report));
                litryn_editor_composition_state state;
                CHECK(stop_target(session, bare[k].at, false, &at));
                CHECK(litryn_editor_session_paragraph_settings(session, at, &state) == LITRYN_OK);
                CHECK(bare[k].styled ? !state.spec.hyphenation &&
                                           state.scopes[LITRYN_COMPOSITION_HYPHENATION] ==
                                               LITRYN_COMPOSITION_PARAGRAPH_SCOPE
                                     : state.spec.composer == LITRYN_COMPOSER_LINE &&
                                           state.scopes[LITRYN_COMPOSITION_COMPOSER] ==
                                               LITRYN_COMPOSITION_LOCAL_SCOPE);
                const litryn_editor_command u = {.sequence = sequence++,
                                                 .revision =
                                                     litryn_editor_session_state(session).revision,
                                                 .kind = LITRYN_EDITOR_UNDO};
                CHECK(litryn_editor_session_execute(session, &u, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
                CHECK(session_holds(session, "\\row{Kk | Ll}"));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.status == LITRYN_OK);
            }
        }
        /* Each paragraph of the cell holding two takes a block of its own there. */
        for (size_t k = 0; k < 2; ++k)
        {
            static const char *const written[2][2] = {
                {"\\cell{\\block(composer: line){Hh}\n\nIi}", "\\cell{\\block(lead){Hh}\n\nIi}"},
                {"\\cell{Hh\n\n\\block(composer: line){Ii}}", "\\cell{Hh\n\n\\block(lead){Ii}}"}};
            for (unsigned styled = 0; styled < 2; ++styled)
            {
                litryn_live_edit_target at;
                CHECK(stop_target(session, k ? 16 : 14, false, &at));
                const litryn_editor_command c = {
                    .sequence = sequence++,
                    .revision = litryn_editor_session_state(session).revision,
                    .kind = styled ? LITRYN_EDITOR_PARAGRAPH_STYLE
                                   : LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
                    .target = at,
                    .format_visual = true,
                    .style = "lead",
                    .composition_field = LITRYN_COMPOSITION_COMPOSER,
                    .composition_amount = LITRYN_COMPOSER_LINE};
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
                CHECK(session_holds(session, written[k][styled]));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.status == LITRYN_OK);
                CHECK(same_as_cold(session, true, &report));
                const litryn_editor_command u = {.sequence = sequence++,
                                                 .revision =
                                                     litryn_editor_session_state(session).revision,
                                                 .kind = LITRYN_EDITOR_UNDO};
                CHECK(litryn_editor_session_execute(session, &u, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
                CHECK(session_holds(session, "\\cell{Hh\n\nIi}"));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.status == LITRYN_OK);
            }
        }
        /* Undo every step back to the source, each equal to cold. */
        for (size_t i = 0; i < steps; ++i)
        {
            const litryn_editor_command c = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
        }
        CHECK(bytes_are(session, source));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        CHECK(same_as_cold(session, true, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    session_native = saved;
    puts("PASS the paragraph controls set and reset a table cell's own composition and paragraph "
         "style (written, bare, with other options, in a header row, in a block, in a Lua-made "
         "block), one of two paragraphs of a cell its own block; equal to cold; Undo exact");
    return true;
}

/* A bare cell's text between its row's `|`s in each byte form (LANGUAGE §8): a middle cell, one
 * opening a line of its own after a `|` ending the line before (with spaces before that line
 * ending, a comment line between, CRLF), one before a `|` opening the next line, one on the row's
 * own opening line, one broken over two lines, one before a line ending that closes the row, and
 * the same with CRLF line endings, and one a `for: \\cell` style restyles. Each control (the
 * paragraph composition, then the paragraph style) writes the \cell round its text alone, the
 * spaces, line endings and comment round it kept the row's trivia; the settings read before and
 * after, each commit equal to cold, Undo exact. A cell a script makes round forwarded text
 * (doc.cell) has no call of its own to write in and refuses, the bytes kept. */
static bool bare_cell_forms(void)
{
#define BC_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n\\style(lead,hyphenate:false)\n" \
    "\\document(style: basic)\n\\paginate(t,width:3.2in,height:9in,margin:0.4in){"
#define BC_CRLF_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt)\r\n\\style(lead,hyphenate:false)\r\n" \
    "\\document(style: basic)\r\n\\paginate(t,width:3.2in,height:9in,margin:0.4in){"

    static const struct
    {
        const char *source;
        size_t at; /* Logical offset of the cell's first stop. */
        /* The row written by the composition control, `@` standing for its option; the style
         * control writes `style:lead` there. */
        const char *expected;
    } rows[] = {
        {BC_HEAD "\\table{\\row{Aa | Bb | Cc}}}\n", 2, "\\row{Aa | \\cell(@){Bb} | Cc}"},
        {BC_HEAD "\\table{\\row{Aa |\n  Bb}}}\n", 2, "\\row{Aa |\n  \\cell(@){Bb}}"},
        {BC_HEAD "\\table{\\row{Aa |  \n  Bb | Cc}}}\n", 2, "\\row{Aa |  \n  \\cell(@){Bb} | Cc}"},
        {BC_HEAD "\\table{\\row{Aa |\n  -- the second\n  Bb}}}\n", 2,
         "\\row{Aa |\n  -- the second\n  \\cell(@){Bb}}"},
        {BC_HEAD "\\table{\\row{Aa\n  | Bb}}}\n", 2, "\\row{Aa\n  | \\cell(@){Bb}}"},
        {BC_HEAD "\\table{\\row{Aa\n  |\n  Bb}}}\n", 2, "\\row{Aa\n  |\n  \\cell(@){Bb}}"},
        {BC_HEAD "\\table{\\row{\n  Aa | Bb}}}\n", 0, "\\row{\n  \\cell(@){Aa} | Bb}"},
        {BC_HEAD "\\table{\\row{Aa |\n  Bb |\n  Cc}}}\n", 4,
         "\\row{Aa |\n  Bb |\n  \\cell(@){Cc}}"},
        {BC_HEAD "\\table{\\row{Aa | Bb at\n    the lowest}}}\n", 2,
         "\\row{Aa | \\cell(@){Bb at\n    the lowest}}"},
        {BC_HEAD "\\table{\\row{Aa | Bb\n}}}\n", 2, "\\row{Aa | \\cell(@){Bb}\n}"},
        {BC_CRLF_HEAD "\\table{\\row{Aa | Bb\r\n}}}\r\n", 2, "\\row{Aa | \\cell(@){Bb}\r\n}"},
        {BC_HEAD "\\table{\\row{Aa | Bb at\r\n    the lowest}}}\r\n", 2,
         "\\row{Aa | \\cell(@){Bb at\r\n    the lowest}}"},
        {BC_CRLF_HEAD "\\table{\\row{Aa |\r\n  Bb}}}\r\n", 2, "\\row{Aa |\r\n  \\cell(@){Bb}}"},
        /* A `for: \\cell` style restyles the bare cell (LANGUAGE §8), which is written alike. */
        {"\\style(for: \\cell, italic: true)\n" BC_HEAD "\\table{\\row{Aa | Bb | Cc}}}\n", 2,
         "\\row{Aa | \\cell(@){Bb} | Cc}"},
    };

    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        for (unsigned styled = 0; styled < 2; ++styled)
        {
            case_line = (int)(2 * row + styled);
            const char *source = rows[row].source;
            char expected[256];
            {
                const char *at = strchr(rows[row].expected, '@');
                CHECK(at);
                snprintf(expected, sizeof(expected), "%.*s%s%s", (int)(at - rows[row].expected),
                         rows[row].expected, styled ? "style: lead" : "composer: line", at + 1);
            }
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2367,
                                                          &policy, source, strlen(source), NULL, 0,
                                                          NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK);
            litryn_live_edit_target at;
            litryn_editor_composition_state state;
            CHECK(stop_target(session, rows[row].at, false, &at));
            CHECK(litryn_editor_session_paragraph_settings(session, at, &state) == LITRYN_OK);
            const litryn_editor_command c = {.sequence = 1,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = styled ? LITRYN_EDITOR_PARAGRAPH_STYLE
                                                            : LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
                                             .target = at,
                                             .format_visual = true,
                                             .style = "lead",
                                             .composition_field = LITRYN_COMPOSITION_COMPOSER,
                                             .composition_amount = LITRYN_COMPOSER_LINE};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const bool committed = receipt.status == LITRYN_OK && receipt.update.committed;
            if (!committed || !strstr(bytes, expected))
            {
                fprintf(stderr, "bare cell form %zu (%s): status %d reason %d\n%.*s\n", row,
                        styled ? "style" : "composition", (int)receipt.status,
                        (int)receipt.format.reason, (int)length, bytes);
                CHECK(false);
            }
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && equals_cold(session, &report));
            CHECK(stop_target(session, rows[row].at, false, &at));
            CHECK(litryn_editor_session_paragraph_settings(session, at, &state) == LITRYN_OK);
            /* The style's hyphenation, from the paragraph style scope; the cell's own composer. */
            CHECK(styled
                      ? !state.spec.hyphenation && state.scopes[LITRYN_COMPOSITION_HYPHENATION] ==
                                                       LITRYN_COMPOSITION_PARAGRAPH_SCOPE
                      : state.spec.composer == LITRYN_COMPOSER_LINE &&
                            state.scopes[LITRYN_COMPOSITION_COMPOSER] ==
                                LITRYN_COMPOSITION_LOCAL_SCOPE);
            const litryn_editor_command u = {.sequence = 2,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &u, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(bytes_are(session, source));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && equals_cold(session, &report));
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
    {
        static const char made[] =
            BC_HEAD "Before.\n\n\\made{Forwarded}}\n"
                    "\\command(made, takes: inline, returns: blocks){ return doc.table{body = "
                    "{doc.row{body = {doc.cell{body = doc.forward(body)}, 'x'}}}} }\n";
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2368, &policy,
                                                      made, sizeof(made) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_editor_receipt receipt;
        const litryn_editor_command trust = {.sequence = 1,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_TRUST};
        CHECK(litryn_editor_session_execute(session, &trust, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        for (unsigned styled = 0; styled < 2; ++styled)
        {
            litryn_live_edit_target at;
            CHECK(stop_target(session, 8, false, &at));
            const litryn_editor_command c = {.sequence = 2 + styled,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = styled ? LITRYN_EDITOR_PARAGRAPH_STYLE
                                                            : LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
                                             .target = at,
                                             .format_visual = true,
                                             .style = "basic",
                                             .composition_field = LITRYN_COMPOSITION_COMPOSER,
                                             .composition_amount = LITRYN_COMPOSER_LINE};
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status != LITRYN_OK && !receipt.update.committed);
            CHECK(bytes_are(session, made));
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
#undef BC_HEAD
#undef BC_CRLF_HEAD
    puts("PASS a bare cell's paragraph composition and style write the \\cell round its text alone "
         "in each byte form (a middle cell, one opening its line after a `|` ending the line "
         "before, with spaces, a comment line or CRLF between, one before a `|` opening a line, "
         "one on the row's opening line, two lines, a line ending before the row's brace, CRLF), "
         "equal to cold, Undo exact; a script's cell round forwarded text refuses");
    return true;
}

/* Cell controls on the bundled Tables example (EDITOR_GUIDE "Tables"): the
 * bare "High water at the outer wall" centred is written as the \cell holding it, its Reset leaves
 * \cell{…}, and "Calm all morning" written beside its span takes hyphenate: false; each equal to
 * cold, Undo exact. The cells are found by trying each line's first stop, every miss undone. */
static bool tables_example_cell_controls(void)
{
    FILE *file = fopen(LITRYN_TEST_ROOT "/examples/tables.litryn", "rb");
    CHECK(file);
    static char example[65536];
    const size_t length = fread(example, 1, sizeof(example) - 1, file);
    CHECK(!ferror(file) && length < sizeof(example) - 1);
    fclose(file);
    example[length] = 0;

    static const struct
    {
        unsigned field, amount;
        const char *expected, *reset;
    } edits[] = {
        {LITRYN_COMPOSITION_ALIGNMENT, 2,
         "| 2.4 m | \\cell(align: center){High water at the outer wall}}",
         "| 2.4 m | \\cell{High water at the outer wall}}"},
        {LITRYN_COMPOSITION_HYPHENATION, 0,
         "{\\cell(hyphenate: false, span: 2){Calm all morning} | 0.3 m at", NULL},
    };

    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2369, &policy,
                                                  example, length, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_editor_receipt receipt;
    litryn_u64 sequence = 1;
    const litryn_editor_command trust = {.sequence = sequence++,
                                         .revision = litryn_editor_session_state(session).revision,
                                         .kind = LITRYN_EDITOR_TRUST};
    CHECK(litryn_editor_session_execute(session, &trust, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK);
    for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
    {
        bool found = false;
        size_t line = SIZE_MAX;
        for (size_t i = 0; !found; ++i)
        {
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            CHECK(i < geometry.count * 2);
            litryn_native_edit_stop stop;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) !=
                    LITRYN_OK ||
                stop.after || stop.line == line)
            {
                continue;
            }
            line = stop.line;
            const litryn_live_edit_target at = {.epoch = snap.epoch,
                                                .generation = snap.generation,
                                                .revision = snap.revision,
                                                .attempt = snap.attempt,
                                                .publication = snap.publication,
                                                .evaluation = geometry.identity.evaluation,
                                                .resources = geometry.identity.resources,
                                                .target = stop.target,
                                                .anchor = i,
                                                .focus = i};
            const litryn_editor_command c = {
                .sequence = sequence++,
                .revision = litryn_editor_session_state(session).revision,
                .kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
                .target = at,
                .format_visual = true,
                .composition_field = (litryn_composition_field)edits[e].field,
                .composition_amount = (long)edits[e].amount};
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
            if (receipt.status != LITRYN_OK || !receipt.update.committed)
            {
                continue;
            }
            size_t n = 0;
            found = strstr((const char *)litryn_editor_session_bytes(session, &n),
                           edits[e].expected) != NULL;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK);
            unsigned undo = 1;
            if (found)
            {
                CHECK(equals_cold(session, &report));
                if (edits[e].reset)
                {
                    litryn_live_edit_target again = at;
                    litryn_live_snapshot now;
                    CHECK(litryn_editor_session_snapshot(session, &now) == LITRYN_OK);
                    again.epoch = now.epoch;
                    again.generation = now.generation;
                    again.revision = now.revision;
                    again.attempt = now.attempt;
                    again.publication = now.publication;
                    litryn_native_edit_view g;
                    CHECK(litryn_native_edit_get(now.interaction, &g) == LITRYN_OK);
                    again.evaluation = g.identity.evaluation;
                    again.resources = g.identity.resources;
                    /* The cell's first stop: its text keeps its logical place. */
                    CHECK(stop_target(session, stop.logical, false, &again));
                    litryn_editor_command r = c;
                    r.sequence = sequence++;
                    r.revision = litryn_editor_session_state(session).revision;
                    r.target = again;
                    r.composition_inherit = true;
                    CHECK(litryn_editor_session_execute(session, &r, &receipt) == LITRYN_OK &&
                          receipt.status == LITRYN_OK && receipt.update.committed &&
                          strstr((const char *)litryn_editor_session_bytes(session, &n),
                                 edits[e].reset));
                    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                          report.status == LITRYN_OK && equals_cold(session, &report));
                    undo = 2;
                }
            }
            while (undo--)
            {
                const litryn_editor_command u = {.sequence = sequence++,
                                                 .revision =
                                                     litryn_editor_session_state(session).revision,
                                                 .kind = LITRYN_EDITOR_UNDO};
                CHECK(litryn_editor_session_execute(session, &u, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.status == LITRYN_OK);
            }
            CHECK(bytes_are(session, example));
        }
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS the walkthrough's table cells on the Tables example: a bare cell centred is "
         "written as its \\cell, Reset leaves \\cell{…}, a spanning cell's hyphenation beside "
         "its span, equal to cold, Undo exact");
    return true;
}

/* Edits at the seam of a row spread over lines (LANGUAGE §8: the rest of a row's line after a
 * `|` is trivia): typing at the second cell's start and at the first's end, deleting the second
 * cell's first letter, Backspace at the second cell's start, Delete at the first's end and a range
 * from the first cell into the second, each with the outcome the one-line row `Aa | Bb` has, the
 * row's trivia kept: the keys at a cell's edge do nothing, the range clears each cell's part
 * (EDITING "Clearing cells"); each commit equal to cold, Undo exact. Logical offsets: "Aa" 0-2,
 * "Bb" 2-4. */
static bool row_line_cell_edits(void)
{
#define RL(row) \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n\\document(style: basic)\n" \
    "\\paginate(t,width:3.2in,height:9in,margin:0.4in){Before.\n\n\\table{\\row{" row "}}\n\n" \
    "After.}\n"
    static const char *const forms[] = {
        RL("Aa | Bb"),
        RL("Aa |\n  Bb"),
        RL("Aa\n  | Bb"),
        RL("Aa\n  |\n  Bb"),
        RL("Aa |  \n  Bb"),
        RL("Aa |\n  -- the second\n  Bb"),
        RL("\n  Aa |\n  Bb\n"),
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\r\n"
        "\\document(style: basic)\r\n\\paginate(t,width:3.2in,height:9in,"
        "margin:0.4in){Before.\r\n\r\n\\table{\\row{Aa |\r\n  Bb}}\r\n\r\n"
        "After.}\r\n",
    };
#undef RL

    /* Before. is 0-7: the table's offsets follow it. */
    enum
    {
        AT = 7
    };

    static const struct
    {
        size_t from, to;
        bool from_after, to_after;
        litryn_live_edit_action action;
        const char *text;
        /* The bytes the commit replaces, and a second part after them; NULL: nothing done. */
        const char *was, *now, *was2, *now2;
    } edits[] = {
        {AT + 2, AT + 2, false, false, LITRYN_LIVE_EDIT_REPLACE_RANGE, "X", "Bb", "XBb", NULL,
         NULL},
        {AT + 2, AT + 2, true, true, LITRYN_LIVE_EDIT_REPLACE_RANGE, "X", "Aa", "AaX", NULL, NULL},
        {AT + 2, AT + 3, false, true, LITRYN_LIVE_EDIT_REPLACE_RANGE, "", "Bb", "b", NULL, NULL},
        {AT + 2, AT + 2, false, false, LITRYN_LIVE_EDIT_DELETE_BACKWARD, NULL, NULL, NULL, NULL,
         NULL},
        {AT + 2, AT + 2, true, true, LITRYN_LIVE_EDIT_DELETE_FORWARD, NULL, NULL, NULL, NULL, NULL},
        {AT + 1, AT + 3, false, true, LITRYN_LIVE_EDIT_REPLACE_RANGE, "", "Aa", "A", "Bb", "b"},
    };

    for (size_t form = 0; form < sizeof(forms) / sizeof(*forms); ++form)
    {
        const char *source = forms[form];
        for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
        {
            case_line = (int)(form * 16 + e);
            char expected[512];
            if (edits[e].was)
            {
                const char *at = strstr(source, edits[e].was);
                CHECK(at && strlen(source) + 8 < sizeof(expected));
                snprintf(expected, sizeof(expected), "%.*s%s%s", (int)(at - source), source,
                         edits[e].now, at + strlen(edits[e].was));
                if (edits[e].was2)
                {
                    char first[512];
                    memcpy(first, expected, sizeof(first));
                    const char *second = strstr(first, edits[e].was2);
                    CHECK(second);
                    snprintf(expected, sizeof(expected), "%.*s%s%s", (int)(second - first), first,
                             edits[e].now2, second + strlen(edits[e].was2));
                }
            }
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2370,
                                                          &policy, source, strlen(source), NULL, 0,
                                                          NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            litryn_live_edit_target a, b;
            CHECK(stop_target(session, edits[e].from, edits[e].from_after, &a));
            if (edits[e].to != edits[e].from || edits[e].to_after != edits[e].from_after)
            {
                CHECK(stop_target(session, edits[e].to, edits[e].to_after, &b));
                a.focus = b.anchor;
            }
            const litryn_editor_command c = {.sequence = 1,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                             .target = a,
                                             .action = edits[e].action,
                                             .text = edits[e].text,
                                             .length = edits[e].text ? strlen(edits[e].text) : 0};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
            const bool committed = receipt.status == LITRYN_OK && receipt.update.committed;
            if (committed != (edits[e].was != NULL) ||
                !bytes_are(session, committed ? expected : source))
            {
                size_t length = 0;
                const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
                fprintf(stderr, "row line edit: form %zu edit %zu %s (refusal %d)\n%.*s\n", form, e,
                        committed ? "committed" : "refused", (int)receipt.edit_refusal, (int)length,
                        bytes);
                CHECK(false);
            }
            if (committed)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                const litryn_editor_command u = {.sequence = 2,
                                                 .revision =
                                                     litryn_editor_session_state(session).revision,
                                                 .kind = LITRYN_EDITOR_UNDO};
                CHECK(litryn_editor_session_execute(session, &u, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
                CHECK(bytes_are(session, source));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            }
            else
            {
                CHECK(receipt.status == LITRYN_OK &&
                      receipt.edit_refusal == LITRYN_LIVE_EDIT_REFUSAL_NONE);
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
    puts("PASS edits at the seam of a row spread over lines (a `|` ending or opening a line, both, "
         "spaces or a comment line before the next cell, the row's opening line, CRLF) have the "
         "one-line row's outcomes, the trivia kept; equal to cold, Undo exact");
    return true;
}

/* Enter, a typed line break and Format in a cell's edges and neighbours (LANGUAGE "Tables"), each
 * committed edit equal to cold and each refusal keeping the bytes: Enter at a bare cell's text end
 * and start, at a written cell's end, over a selection across a Strong in one cell and in an empty
 * \\cell{} writes `\\newline()`, and so do Enter and a typed line break in a turned cell, and
 * Enter over a selection across a written cell's two paragraphs, joining them (the general edit). A
 * named format is written in a bare and a written cell, an item, a caption and a turned cell; a
 * paragraph style is a cell's, an item's or a caption's own `style:` option (a bare cell's written
 * as the \\cell holding its text), and in a cell of two paragraphs one's own \\block. Strong beside
 * a \\format in a paragraph is written as elsewhere (marks_in_format_scope holds the rest). */
static bool cell_edges_and_formats(void)
{
#define ART \
    "\\style(accent, font-size: 14pt)\n\\artwork(dot){\\rectangle(x:0in,y:0in,width:1in," \
    "height:1in,fill:(r:1,g:2,b:3))}\n"
    static const char *const sources[] = {
        ART "\\paginate(s){\\table{\\row{ab cd | ef}\n\\row{\\cell{gh} | i\\strong{jk}l}\n"
            "\\row{\\cell{m\n\nno} | p}}\n\nAfter.}\n",
        ART "\\paginate(s){\\table{\\row{ab | \\cell{}}}\n\nAfter.}\n",
        ART "\\paginate(s){\\table{\\row(min-height:20mm){\\cell(rotation:90deg){ab cd} | x}}\n\n"
            "After.}\n",
        ART "\\paginate(s){\\list{\\item{ab cd}\\item{ef}}\n\nAfter.}\n",
        ART "\\paginate(s){\\figure{\\group(width:1in,height:1in){\\dot}\n\\caption{ab cd}}\n\n"
            "After.}\n",
        "\\paginate(s){Hello \\format(italic: true){world} there.}\n",
    };

    enum
    {
        ENTER,
        NAMED,
        PARAGRAPH_STYLE,
        LINE_BREAK,
        STRONG
    };

    static const struct
    {
        size_t source;
        int kind;
        size_t from;
        bool from_after;
        size_t to;
        bool to_after;
        const char *expected; /* Bytes the edit writes, in the source; NULL: refused. */
    } rows[] = {
        {0, ENTER, 5, true, 5, true, "{ab cd\\newline | ef}"},
        {0, ENTER, 5, false, 5, false, "{ab cd | \\newline()ef}"},
        {0, ENTER, 0, false, 0, false, "{\\newline()ab cd | ef}"},
        {0, ENTER, 9, true, 9, true, "\\cell{gh\\newline}"},
        {0, ENTER, 9, false, 11, true, "| \\newline\\strong{k}l}"},
        {0, ENTER, 13, false, 15, true, "\\cell{\\newline()o}"},
        {1, ENTER, 2, false, 2, false, "\\cell{\\newline}"},
        {2, ENTER, 2, false, 2, false, "{ab\\newline\\space()cd}"},
        {2, LINE_BREAK, 2, false, 2, false, "{ab\\newline\\space()cd}"},
        {2, NAMED, 0, false, 2, true, "{\\format(accent){ab} cd}"},
        {0, NAMED, 0, false, 2, true, "{\\format(accent){ab} cd | ef}"},
        {0, NAMED, 7, false, 8, true, "\\cell{\\format(accent){g}h}"},
        {3, NAMED, 3, false, 5, true, "\\item{\\format(accent){ab} cd}"},
        {4, NAMED, 10, false, 12, true, "\\caption{\\format(accent){ab} cd}"},
        {0, PARAGRAPH_STYLE, 0, false, 5, true, "{\\cell(style: accent){ab cd} | ef}"},
        {0, PARAGRAPH_STYLE, 7, false, 9, true, "\\cell(style: accent){gh}"},
        {0, PARAGRAPH_STYLE, 13, false, 14, true, "\\cell{\\block(accent){m}\n\nno}"},
        {2, PARAGRAPH_STYLE, 0, false, 5, true, "\\cell(style:accent,rotation:90deg){ab cd}"},
        {3, PARAGRAPH_STYLE, 3, false, 8, true, "\\item(style: accent){ab cd}"},
        {4, PARAGRAPH_STYLE, 10, false, 15, true, "\\caption(style: accent){ab cd}"},
        {5, STRONG, 0, false, 5, true, "{\\strong{Hello} \\format(italic: true){world} there.}"},
    };

#undef ART
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        case_line = (int)row;
        const char *source = sources[rows[row].source];
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2000, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target a, b;
        CHECK(stop_target(session, rows[row].from, rows[row].from_after, &a));
        if (rows[row].to != rows[row].from || rows[row].to_after != rows[row].from_after)
        {
            CHECK(stop_target(session, rows[row].to, rows[row].to_after, &b));
            a.focus = b.anchor;
        }
        litryn_editor_command c = {.sequence = 1,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = a,
                                   .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
        const int kind = rows[row].kind;
        if (kind == NAMED || kind == PARAGRAPH_STYLE)
        {
            c.kind = kind == NAMED ? LITRYN_EDITOR_TEXT_STYLE : LITRYN_EDITOR_PARAGRAPH_STYLE;
            c.format_visual = true;
            c.style = "accent";
        }
        else if (kind == STRONG)
        {
            c.kind = LITRYN_EDITOR_SET_FORMAT;
            c.format_visual = true;
            c.wrapper = LITRYN_AUTHORED_WRAPPER_STRONG;
            c.wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON;
        }
        else if (kind == LINE_BREAK)
        {
            c.action = LITRYN_LIVE_EDIT_REPLACE_RANGE;
            c.text = "\n";
            c.length = 1;
        }
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
        const bool committed = receipt.status == LITRYN_OK && receipt.update.committed;
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        if (committed != (rows[row].expected != NULL) ||
            (committed && !strstr(bytes, rows[row].expected)))
        {
            fprintf(stderr, "cell edges: row %zu %s: %.*s\n", row,
                    committed ? "committed" : "refused", (int)length, bytes);
            CHECK(false);
        }
        if (committed)
        {
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        else
        {
            CHECK(bytes_are(session, source));
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS Enter at a cell's edges, across a Strong, in an empty \\cell{} writes a line "
         "break, "
         "and in a turned cell; across a cell's paragraphs it joins them; named formats are "
         "written in "
         "containers and turned text; paragraph styles are a cell's own option; neighbours keep "
         "their outcomes");
    return true;
}

/* The session's facts equal those of `twin` composed cold: the same pages, lines and cells. */
static bool facts_like(litryn_editor_session *s, const litryn_live_report *warm_report,
                       const char *twin)
{
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 7, &policy, twin,
                                                  strlen(twin), NULL, 0, NULL, &cold) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(cold, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    litryn_vector warm = {0}, expected = {0};
    CHECK(litryn_editor_session_facts(s, warm_report->revision, warm_report->publication,
                                      16 * 1024 * 1024, &warm) == LITRYN_OK);
    CHECK(litryn_editor_session_facts(cold, report.revision, report.publication, 16 * 1024 * 1024,
                                      &expected) == LITRYN_OK);
    const bool same =
        warm.length == expected.length && !memcmp(warm.data, expected.data, expected.length);
    litryn_vector_destroy(&warm);
    litryn_vector_destroy(&expected);
    litryn_editor_session_destroy(cold);
    CHECK(!memory.live_count);
    return same;
}

/* A row's line endings changed by Source edits on a live session (LANGUAGE §8: the rest of a
 * row's line after its brace or a `|` is trivia): a `|` made to end its line, one made to open a
 * line, the row's opening line broken, then a blank line put into the row (the lowering problem at
 * that blank line, located; Undo takes it out) and a comment line put before the next cell (a
 * Source edit's text is LF-normalized: CRLF rows open in bare_cell_forms and row_line_cell_edits).
 * Each state equals cold and sets the one-line row's facts; Undo walks back
 * to the exact source, each step equal to cold. As the session's default, and as the worker runs
 * it, with publication reuse on and verified. */
static bool row_line_endings_live(void)
{
#define RLL(row) \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n\\document(style: basic)\n" \
    "\\paginate(t,width:3.2in,height:9in,margin:0.4in){Before.\n\n\\table{\\row{" row "}}\n\n" \
    "After.}\n"
    static const char source[] = RLL("Aa | Bb | Cc");
#undef RLL

    static const struct
    {
        const char *from, *to;
    } steps[] = {
        {"Aa | Bb", "Aa |\n  Bb"},
        {"Bb | Cc", "Bb\n  | Cc"},
        {"\\row{Aa", "\\row{\n  Aa"},
        {"Aa |\n  Bb", "Aa |\n\n  Bb"}, /* A blank line: a problem at it, then undone. */
        {"|\n  Bb", "|\n  -- the second\n  Bb"},
    };

    for (int lane = 0; lane < 3; ++lane)
    {
        litryn_live_native_policy worker = worker_policy(lane == 2);
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (lane)
            policy.native = &worker;
        test_allocator_state memory = {0};
        litryn_editor_session *session;
        litryn_live_report report;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2371, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        size_t sequence = 1, done = 0;
        for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
        {
            case_line = lane * 16 + (int)k;
            const bool blank = strstr(steps[k].to, "\n\n") != NULL;
            if (!blank)
            {
                CHECK(replace_in(session, steps[k].from, steps[k].to, sequence++, &report));
                ++done;
                CHECK(equals_cold(session, &report));
                if (!facts_like(session, &report, source))
                {
                    fprintf(stderr, "row line endings: lane %d step %zu sets other facts\n", lane,
                            k);
                    CHECK(false);
                }
                continue;
            }
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, steps[k].from);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(steps[k].from), steps[k].to,
                                                        strlen(steps[k].to)};
            const litryn_editor_command edit = {.sequence = sequence++,
                                                .revision =
                                                    litryn_editor_session_state(session).revision,
                                                .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                                .changes = &change,
                                                .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            /* The table, a call in text, stands as its bytes (LANGUAGE "Problems and their
             * stand-ins"). */
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK);
            /* The blank line's own line break, after the `|`'s. */
            const size_t line = at + (size_t)(strstr(steps[k].to, "\n\n") - steps[k].to) + 1;
            litryn_editor_problem problems[8];
            const size_t n = litryn_editor_session_problems_from(session, &report, 0, problems, 8);
            bool located = false;
            for (size_t i = 0; i < n; ++i)
            {
                located |= problems[i].code == LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                                                   LITRYN_PUBLISHING_HINT_ROW_BLANK_LINE &&
                           problems[i].from == line && problems[i].to == line + 1;
            }
            if (!located)
                fprintf(stderr, "row blank line, lane %d: not at %zu (%zu problems)\n", lane, line,
                        n);
            CHECK(located);
            const litryn_editor_command u = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &u, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(equals_cold(session, &report) && facts_like(session, &report, source));
        }
        for (size_t k = 0; k < done; ++k)
        {
            const litryn_editor_command u = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &u, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(equals_cold(session, &report));
        }
        CHECK(bytes_are(session, source));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS a row's line endings changed by Source edits (a `|` ending or opening a line, the "
         "row's opening line, a comment line) keep the one-line row's facts, a blank line in "
         "it is the problem at that line; each step and its Undo equal to cold, as the session's "
         "default and as the worker runs it, reuse on and verified");
    return true;
}

/* A command of the paragraph controls, and what it writes before and after a paragraph's text. */
typedef struct paragraph_command
{
    litryn_editor_command given;
    const char *open, *close;
} paragraph_command;

static const paragraph_command paragraph_commands[] = {
    {{.kind = LITRYN_EDITOR_PARAGRAPH_STYLE, .format_visual = true, .style = "roomy"},
     "\\block(roomy){",
     "}"},
    {{.kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
      .format_visual = true,
      .composition_field = LITRYN_COMPOSITION_ALIGNMENT,
      .composition_amount = 2},
     "\\block(align: center){",
     "}"},
    {{.kind = LITRYN_EDITOR_PARAGRAPH_FIELDS,
      .format_visual = true,
      .furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
      .frame_fields = 2,
      .paragraph_field = LITRYN_PUBLISHING_KEEP_TOGETHER,
      .paragraph_choice = 1,
      .paragraph_length = {{0, 1, false}, {0, 1, false}}},
     "\\block(keep-together: true){",
     "}"},
    {{.kind = LITRYN_EDITOR_PARAGRAPH_FIELDS,
      .format_visual = true,
      .furniture_field = LITRYN_LIVE_PARAGRAPH_BOX_ON},
     "\\block(stroke: black){",
     "}"},
    {{.kind = LITRYN_EDITOR_PARAGRAPH_KIND, .format_visual = true, .level = 2},
     "\\heading(level: 2){",
     "}"},
    {{.kind = LITRYN_EDITOR_PARAGRAPH_KIND,
      .format_visual = true,
      .paragraph_kind = LITRYN_LIVE_KIND_LIST},
     "\\list{\n  \\item{",
     "}\n}"},
    {{.kind = LITRYN_EDITOR_PARAGRAPH_KIND,
      .format_visual = true,
      .paragraph_kind = LITRYN_LIVE_KIND_NUMBERED},
     "\\list(kind: numbered){\n  \\item{",
     "}\n}"},
    {{.kind = LITRYN_EDITOR_PARAGRAPH_KIND,
      .format_visual = true,
      .paragraph_kind = LITRYN_LIVE_KIND_QUOTE},
     "\\quote{",
     "}"},
};

/* `marked` without its marks `~`, and where they stand in it, a selection's two ends or a caret:
 * places of the text the editor shows (litryn_source_projection), UTF-16 code units in which a CRLF
 * counts one and a byte order mark none. */
static bool unmarked(const char *marked, char *out, size_t room, size_t at[2])
{
    const char *const text = marked + (strncmp(marked, "\357\273\277", 3) ? 0 : 3);
    size_t length = 0, units = 0, marks = 0;
    for (const char *b = marked; *b; ++b)
    {
        CHECK(length + 1 < room && (*b != '~' || marks < 2));
        if (*b == '~')
        {
            at[marks++] = units;
            continue;
        }
        const unsigned char byte = (unsigned char)*b;
        const bool begins = (byte < 0x80 || byte >= 0xC0) && b >= text;
        units += begins && !(byte == '\r' && b[1] == '\n');
        units += byte >= 0xF0;
        out[length++] = *b;
    }
    out[length] = 0;
    CHECK(marks);
    at[1] = marks == 1 ? at[0] : at[1];
    return true;
}

/* The selection on the page at the marks of the document's text `marked`. */
static bool marks_target(litryn_editor_session *session, const char *marked,
                         litryn_live_edit_target *target)
{
    char source[1200];
    size_t at[2];
    litryn_live_edit_target start, end;
    CHECK(unmarked(marked, source, sizeof(source), at) && bytes_are(session, source));
    const bool placed = ready(session) && byte_stop(session, at[0], &start) &&
                        byte_stop(session, at[1], &end) &&
                        target_of(session, start.anchor, end.anchor, target);
    if (!placed)
    {
        fprintf(stderr, "no selection at %zu-%zu of\n%s", at[0], at[1], source);
    }
    return placed;
}

/* `command` at the marks of the document's text `marked`, a selection on the page or, where the
 * command says so, in Source. */
static bool given_at(litryn_editor_session *session, litryn_u64 *sequence,
                     const paragraph_command *command, const char *marked,
                     litryn_editor_receipt *receipt)
{
    char source[1200];
    size_t at[2];
    litryn_editor_command c = command->given;
    CHECK(unmarked(marked, source, sizeof(source), at) && ready(session));
    if (c.format_visual)
    {
        CHECK(marks_target(session, marked, &c.target));
    }
    else
    {
        c.from = at[0];
        c.to = at[1];
    }
    c.sequence = (*sequence)++;
    c.revision = litryn_editor_session_state(session).revision;
    CHECK(litryn_editor_session_execute(session, &c, receipt) == LITRYN_OK);
    return true;
}

/* The command given at the marks of `before` writes `after`, the selection where its marks stand,
 * or, `after` NULL, is refused and leaves everything as it was. One Undo gives the bytes back and
 * one Redo what was written; the document is left as it was. */
static bool paragraph_command_writes(litryn_editor_session *session, litryn_u64 *sequence,
                                     const paragraph_command *command, const char *before,
                                     const char *after, bool cold)
{
    char source[1200], expected[1200];
    size_t from[2], to[2] = {0};
    litryn_live_edit_target target;
    litryn_live_report report;
    litryn_editor_receipt receipt;
    CHECK(unmarked(before, source, sizeof(source), from) &&
          (!after || unmarked(after, expected, sizeof(expected), to)));
    litryn_editor_problem listed[1];
    const litryn_u64 revision = litryn_editor_session_state(session).revision;
    const litryn_source_history_info history = litryn_editor_session_history(session);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
    const size_t problems = litryn_editor_session_problems_from(session, &report, 0, listed, 1);
    CHECK(given_at(session, sequence, command, before, &receipt));
    if ((receipt.status == LITRYN_OK) != (after != NULL) ||
        (after && !bytes_are(session, expected)))
    {
        size_t length;
        const unsigned char *const bytes = litryn_editor_session_bytes(session, &length);
        fprintf(stderr, "%s: status %d, reason %u, at %zu-%zu of\n%s\nwrites\n%.*s\n",
                command->open, (int)receipt.status, (unsigned)receipt.format.reason, from[0],
                from[1], source, (int)length, (const char *)bytes);
    }
    if (!after)
    {
        const litryn_source_history_info kept = litryn_editor_session_history(session);
        CHECK(receipt.status != LITRYN_OK && !receipt.update.committed && !receipt.has_selection &&
              bytes_are(session, source) &&
              litryn_editor_session_state(session).revision == revision &&
              kept.steps == history.steps && kept.cursor == history.cursor &&
              kept.content == history.content);
        return true;
    }
    CHECK(receipt.status == LITRYN_OK && receipt.update.committed && bytes_are(session, expected));
    if (!receipt.has_selection || receipt.selection_from != to[0] || receipt.selection_to != to[1])
    {
        fprintf(stderr, "%s: selection %zu-%zu, not %zu-%zu, in\n%s", command->open,
                receipt.selection_from, receipt.selection_to, to[0], to[1], expected);
    }
    CHECK(receipt.has_selection && receipt.selection_from == to[0] &&
          receipt.selection_to == to[1]);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY &&
          litryn_editor_session_problems_from(session, &report, 0, listed, 1) <= problems);
    CHECK(!cold || same_as_cold(session, true, &report));
    CHECK(settled_selection(session, &target));
    static const litryn_editor_command_kind steps[] = {LITRYN_EDITOR_UNDO, LITRYN_EDITOR_REDO,
                                                       LITRYN_EDITOR_UNDO};
    for (size_t i = 0; i < sizeof(steps) / sizeof(*steps); ++i)
    {
        const litryn_editor_command step = {.sequence = (*sequence)++,
                                            .revision =
                                                litryn_editor_session_state(session).revision,
                                            .kind = steps[i]};
        CHECK(litryn_editor_session_execute(session, &step, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK &&
              bytes_are(session, steps[i] == LITRYN_EDITOR_UNDO ? source : expected));
    }
    return true;
}

/* A paragraph that starts or ends in a command inside the line, or is all in one, takes every
 * paragraph command as other text does, at a caret and with its words selected: what the command
 * writes stands outside, the paragraph's text as it was written. */
static bool paragraph_commands_beside_inline_commands(void)
{
    static const char *const commands[][2] = {
        {"\\strong{", "}"},
        {"\\emph{", "}"},
        {"\\strike{", "}"},
        {"\\underline{", "}"},
        {"^{", "}"},
        {"_{", "}"},
        {"\\color(red){", "}"},
        {"\\format(font-size: 16pt){", "}"},
        {"\\format(heavy){", "}"},
        {"\\nobreak{", "}"},
        {"\\link(\"https://a.example\"){", "}"},
        {"\\verb{", "}"},
        {"\\verb[[", "]]"},
        {"[[", "]]"},
        {"\\format(font-size: 16pt){\\color(red){", "}}"},
        {"\\link(\"https://a.example\"){\\strong{", "}}"},
    };
    /* The paragraph's text, `<` and `>` where the command opens and closes. */
    static const char *const places[] = {"<First words> and more", "More and <last words>",
                                         "<All of it>"};
    static const char before[] =
        "\\let(red: (r: 200, g: 0, b: 0))\n\\style(basic, font-family: \"Tinos\")\n"
        "\\style(heavy, font-weight: 700)\n\\style(roomy, space-after: 12pt)\n"
        "\\document(style: basic)\n"
        "\\paginate(t){\nBefore it.\n\n";
    static const char after[] = "\n\nAfter it.\n}\n";
    size_t made = 0;
    for (size_t k = 0; k < sizeof(commands) / sizeof(*commands); ++k)
    {
        for (size_t p = 0; p < sizeof(places) / sizeof(*places); ++p)
        {
            char text[256] = "", source[1024], expected[1200], chosen[300];
            size_t letters[2] = {SIZE_MAX, 0}; /* The first one, and past the last. */
            for (const char *b = places[p]; *b; ++b)
            {
                const size_t length = strlen(text);
                const char one[2] = {*b, 0};
                const bool letter = *b != '<' && *b != '>';
                strcat(text, *b == '<' ? commands[k][0] : *b == '>' ? commands[k][1] : one);
                letters[0] = letter && letters[0] == SIZE_MAX ? length : letters[0];
                letters[1] = letter ? length + 1 : letters[1];
            }
            snprintf(source, sizeof(source), "%s%s%s", before, text, after);
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            litryn_editor_session *session;
            litryn_u64 sequence = 1;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2391,
                                                          &policy, source, strlen(source), NULL, 0,
                                                          NULL, &session) == LITRYN_OK);
            for (size_t c = 0; c < sizeof(paragraph_commands) / sizeof(*paragraph_commands); ++c)
            {
                const paragraph_command *const command = &paragraph_commands[c];
                const size_t ends[][2] = {
                    {letters[0], letters[0]}, {letters[1], letters[1]}, {letters[0], letters[1]}};
                for (size_t e = 0; e < sizeof(ends) / sizeof(*ends); ++e, ++made)
                {
                    const size_t from = ends[e][0], to = ends[e][1];
                    snprintf(chosen, sizeof(chosen), "%.*s~%.*s%s%s", (int)from, text,
                             (int)(to - from), text + from, to > from ? "~" : "", text + to);
                    snprintf(source, sizeof(source), "%s%s%s", before, chosen, after);
                    snprintf(expected, sizeof(expected), "%s%s%s%s%s", before, command->open,
                             chosen, command->close, after);
                    CHECK(paragraph_command_writes(session, &sequence, command, source, expected,
                                                   e == 0 && c == (k + p) % 8));
                }
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
    printf("PASS %zu paragraph commands beside inline commands stand outside them, Undo exact\n",
           made);
    return true;
}

/* The caret's reading in `marked`, whose one paragraph is centred, says so as the paragraph's own;
 * of several paragraphs it names no scope. */
static bool centre_read(litryn_editor_session *session, const char *marked)
{
    static const char own[] = "{\"scopes\":[{\"own\":true,", none[] = "{\"scopes\":[],";
    litryn_live_edit_target target;
    litryn_vector json;
    CHECK(marks_target(session, marked, &target) &&
          paragraph_fields(session, target, 16384, &json) == LITRYN_OK &&
          litryn_vector_append(&json, "", 1) == LITRYN_OK);
    const char *const read = json.data;
    const char *const centre = strstr(read, "[\"align\",\"center\",");
    const char *const end = strchr(read, '}');
    const bool said = !strncmp(read, none, sizeof(none) - 1) ||
                      (!strncmp(read, own, sizeof(own) - 1) && centre && end && centre < end);
    if (!said)
    {
        fprintf(stderr, "reads %s\nof\n%s\n", read, marked);
    }
    litryn_vector_destroy(&json);
    return said;
}

/* Centre at the marks of `before` wrote `after`; its reset there gives the bytes back, no `\\block`
 * left behind. */
static bool centre_taken_back(litryn_editor_session *session, litryn_u64 *sequence,
                              const char *before, const char *after)
{
    paragraph_command centre = {.given = {.kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
                                          .format_visual = true,
                                          .composition_field = LITRYN_COMPOSITION_ALIGNMENT,
                                          .composition_amount = 2}};
    char source[1200];
    size_t at[2];
    litryn_editor_receipt receipt;
    CHECK(unmarked(before, source, sizeof(source), at));
    CHECK(given_at(session, sequence, &centre, before, &receipt) && receipt.status == LITRYN_OK);
    CHECK(ready(session) && centre_read(session, after));
    centre.given.composition_inherit = true;
    CHECK(given_at(session, sequence, &centre, after, &receipt));
    if (receipt.status != LITRYN_OK || !bytes_are(session, source))
    {
        fprintf(stderr, "reset, status %d, reason %u, at\n%s", (int)receipt.status,
                (unsigned)receipt.format.reason, after);
    }
    CHECK(receipt.status == LITRYN_OK && bytes_are(session, source));
    return true;
}

/* Outcomes of a paragraph command that are none it has round any text (paragraph_commands_at). */
static const char refused[] = "", unasked[] = "";

/* The paragraph commands given on the page in the text of a document's paginate, `named` its name
 * and options: `~` stands at the ends of what is selected, once for a caret, `<` and `>` round the
 * paragraph or paragraphs. Each writes what it writes round any text there, or made[c] in place of
 * all that where one is given. */
static bool paragraph_commands_at(const char *named, const char *text, const char *const made[8],
                                  size_t *count)
{
    static const char after[] = "\n}\n";

    static const struct
    {
        const char *call, *declaration;
    } commands[] = {
        {"\\marking{", "\\command(marking, takes: inline){return doc.forward(body)}\n"},
        {"\\both{", "\\command(both, takes: blocks){return doc.forward(body)}\n"},
        {"\\boxed{",
         "\\command(boxed, takes: blocks, returns: blocks){return doc.forward(body)}\n"},
        {"\\stamp", "\\command(stamp){return 'Q'}\n"},
        {"\\quoted{", "\\command(quoted, takes: inline){"
                      "return doc.content{'<', doc.forward(body), '>'}}\n"},
        {"\\led{", "\\command(led, takes: blocks){return doc.content{'At ', doc.forward(body)}}\n"},
        {"\\titled{", "\\command(titled, takes: blocks, returns: blocks){"
                      "return doc.block{body = doc.content{'At ', doc.forward(body)}}}\n"},
        {"\\remark{", "\\command(remark, takes: inline){"
                      "return doc.footnote(doc.content{'At ', doc.forward(body)})}\n"},
    };

    char before[900];
    size_t declared = 0;
    for (size_t i = 0; i < sizeof(commands) / sizeof(*commands); ++i)
    {
        declared += strstr(text, commands[i].call)
                        ? (size_t)snprintf(before + declared, sizeof(before) - declared, "%s",
                                           commands[i].declaration)
                        : 0;
    }
    snprintf(before + declared, sizeof(before) - declared,
             "\\style(basic, font-family: \"Tinos\")\n\\style(roomy, space-after: 12pt)\n"
             "\\document(style: basic)\n\\paginate(%s){\n",
             named);
    const char *const from = strchr(text, '<'), *const to = strrchr(text, '>');
    CHECK(from && to && from < to);
    const int lead = (int)(from - text), held = (int)(to - from - 1);
    char marked[1200], source[1200], expected[1200];
    size_t marks[2];
    snprintf(marked, sizeof(marked), "%s%.*s%.*s%s%s", before, lead, text, held, from + 1, to + 1,
             after);
    CHECK(unmarked(marked, source, sizeof(source), marks));
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session;
    litryn_u64 sequence = 1;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2392, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_editor_receipt receipt;
    const litryn_editor_command trust = {
        .sequence = sequence++, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
    CHECK(!declared || (litryn_editor_session_execute(session, &trust, &receipt) == LITRYN_OK &&
                        receipt.status == LITRYN_OK));
    for (size_t c = 0; c < sizeof(paragraph_commands) / sizeof(*paragraph_commands); ++c)
    {
        const paragraph_command *const command = &paragraph_commands[c];
        if (made[c] == unasked)
        {
            continue;
        }
        if (made[c])
        {
            snprintf(expected, sizeof(expected), "%s%.*s%s%s%s", before, lead, text, made[c],
                     to + 1, after);
        }
        else
        {
            snprintf(expected, sizeof(expected), "%s%.*s%s%.*s%s%s%s", before, lead, text,
                     command->open, held, from + 1, command->close, to + 1, after);
        }
        CHECK(paragraph_command_writes(session, &sequence, command, marked,
                                       made[c] == refused ? NULL : expected, *count % 8 == 0));
        /* A cell keeps its \\cell. */
        CHECK(command->given.composition_amount != 2 || made[c] == refused ||
              strstr(expected, "\\cell(align") ||
              centre_taken_back(session, &sequence, marked, expected));
        ++*count;
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    return true;
}

/* `text`, each `#` in it `word`. */
static void put_in(char *out, size_t room, const char *text, const char *word)
{
    size_t length = 0;
    out[0] = 0;
    for (; *text; ++text)
    {
        const char one[2] = {*text, 0};
        length += (size_t)snprintf(out + length, room - length, "%s", *text == '#' ? word : one);
    }
}

/* A block and text right under it or above it, no blank line between, are two paragraphs on the
 * page, and every paragraph command takes them so: what it writes stands round the one, or round
 * each where both are selected. */
static bool paragraph_commands_beside_blocks(void)
{
    static const char *const blocks[] = {
        "\\heading{Title}",
        "\\block(tracking: 0.05em){Title}",
        "\\quote{Quoted.}",
        "\\figure{\\rectangle(width: 1in, height: 0.3in, fill: gray)}",
        "\\table{\n  \\row{a | b}\n}",
        "\\contents",
        "\\verbatim{let a = 1}",
        "\\equation{a + b}",
        "\\list{\n  \\item{Item.}\n}",
    };
    static const char *const texts[] = {
        "#\n<~Words.>",
        "<Words.~>\n#",
        "#\n<~Words.~>\n#",
        "# <~Words.> #",
        "#\n-- note\n<~Words.>\n  -- another\n#",
    };
    const litryn_font_resource plain = session_native.math_font;
    litryn_vector maths = {0};
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &maths));
    session_native.math_font = (litryn_font_resource){.bytes = maths.data, .length = maths.length};
    size_t count = 0;
    char text[512];
    for (size_t b = 0; b < sizeof(blocks) / sizeof(*blocks); ++b)
    {
        /* Text beside a list of its kind joins it: the cases below. */
        const char *const made[8] = {[5] = strstr(blocks[b], "\\list") ? unasked : NULL};
        for (size_t t = 0; t < sizeof(texts) / sizeof(*texts); ++t)
        {
            put_in(text, sizeof(text), texts[t], blocks[b]);
            CHECK(paragraph_commands_at("t", text, made, &count));
        }
    }

    static const struct
    {
        const char *text, *made[8]; /* A style, Centre, Keep together, a box, Heading 2, a list, a
                                     * numbered list and Quote. */
    } cases[] = {
        {"<\\heading{~Title}>\nWords.",
         {"\\heading(style: roomy){~Title}", "\\heading(align: center){~Title}",
          "\\heading(keep-together: true){~Title}", "\\heading(stroke: black){~Title}",
          "\\heading(level: 2){~Title}", "\\list{\n  \\item{\\heading{~Title}}\n}\n",
          "\\list(kind: numbered){\n  \\item{\\heading{~Title}}\n}\n",
          "\\quote{\\heading{~Title}}\n"}},
        /* What may stand within a paragraph is set apart from the text beside it by a blank line.
         */
        {"Words.\n<\\heading{Title~}>",
         {unasked, unasked, unasked, unasked, unasked, "\n\\list{\n  \\item{\\heading{Title~}}\n}",
          "\n\\list(kind: numbered){\n  \\item{\\heading{Title~}}\n}",
          "\n\\quote{\\heading{Title~}}"}},
        {"<\\block(tracking: 0.05em){~Title}>\nWords.",
         {"\\block(roomy, tracking: 0.05em){~Title}",
          "\\block(align: center, tracking: 0.05em){~Title}",
          "\\block(tracking: 0.05em, keep-together: true){~Title}",
          "\\block(tracking: 0.05em, stroke: black){~Title}",
          "\\block(tracking: 0.05em){\\heading(level: 2){~Title}}",
          "\\list{\n  \\item{\\block(tracking: 0.05em){~Title}}\n}\n",
          "\\list(kind: numbered){\n  \\item{\\block(tracking: 0.05em){~Title}}\n}\n",
          "\\quote{\\block(tracking: 0.05em){~Title}}\n"}},
        /* Past a table among its lines a paragraph goes on; one alone is no paragraph. */
        {"Words.\n\\table{\n  \\row{a | b}\n}\n<\\heading{Title~}>",
         {unasked, unasked, unasked, unasked, unasked, "\n\\list{\n  \\item{\\heading{Title~}}\n}",
          "\n\\list(kind: numbered){\n  \\item{\\heading{Title~}}\n}",
          "\n\\quote{\\heading{Title~}}"}},
        {"\\table{\n  \\row{a | b}\n}\n<\\heading{Title~}>",
         {unasked, unasked, unasked, unasked, unasked, NULL, NULL, NULL}},
        /* A list's text is set apart, as it gives way, from what it would be one paragraph with. */
        {"\\heading{Title}\n<\\list{\n  \\item{~Words.}\n}>\n\\heading{More}",
         {unasked, unasked, unasked, unasked, unasked, "~Words.", unasked, unasked}},
        {"More.\n<\\list{\n  \\item{~Words.}\n}>\n\\table{\n  \\row{a | b}\n}",
         {unasked, unasked, unasked, unasked, unasked, "\n~Words.\n", unasked, unasked}},
        {"\\ellipse(anchor: free, width: 1in, height: 1in) "
         "\\ellipse(anchor: free, width: 1in, height: 1in)\n<\\list{\n  \\item{~Words.}\n}>",
         {unasked, unasked, unasked, unasked, unasked, "~Words.", unasked, unasked}},
        /* Quote takes away the one a paragraph stands in, and leaves it where others stand in
         * none, which it quotes. */
        {"<\\quote{~Quoted.}>\nWords.",
         {"\\quote(style: roomy){~Quoted.}", "\\quote(align: center){~Quoted.}",
          "\\quote(keep-together: true){~Quoted.}", "\\quote(stroke: black){~Quoted.}",
          "\\quote{\\heading(level: 2){~Quoted.}}", "\\list{\n  \\item{\\quote{~Quoted.}}\n}",
          "\\list(kind: numbered){\n  \\item{\\quote{~Quoted.}}\n}", "~Quoted.\n"}},
        {"<\\heading{~Title}\nWords.~>",
         {"\\heading(style: roomy){~Title}\n\\block(roomy){Words.~}",
          "\\heading(align: center){~Title}\n\\block(align: center){Words.~}",
          "\\heading(keep-together: true){~Title}\n\\block(keep-together: true){Words.~}", refused,
          "\\heading(level: 2){~Title}\n\\heading(level: 2){Words.~}",
          "\\list{\n  \\item{\\heading{~Title}}\n  \\item{Words.~}\n}",
          "\\list(kind: numbered){\n  \\item{\\heading{~Title}}\n  \\item{Words.~}\n}",
          "\\quote{\\heading{~Title}\nWords.~}"}},
        {"<Wo~rds.\n-- note\n  \\heading{Ti~tle}>",
         {"\\block(roomy){Wo~rds.}\n-- note\n  \\heading(style: roomy){Ti~tle}",
          "\\block(align: center){Wo~rds.}\n-- note\n  \\heading(align: center){Ti~tle}",
          "\\block(keep-together: true){Wo~rds.}\n-- note\n"
          "  \\heading(keep-together: true){Ti~tle}",
          refused, "\\heading(level: 2){Wo~rds.}\n-- note\n  \\heading(level: 2){Ti~tle}",
          "\\list{\n  \\item{Wo~rds.}\n-- note\n  \\item{\\heading{Ti~tle}}\n}",
          "\\list(kind: numbered){\n  \\item{Wo~rds.}\n-- note\n  \\item{\\heading{Ti~tle}}\n}",
          "\\quote{Wo~rds.\n-- note\n  \\heading{Ti~tle}}"}},
        {"<\\block(tracking: 0.05em){~Title}\nWords.~>",
         {"\\block(roomy, tracking: 0.05em){~Title}\n\\block(roomy){Words.~}",
          "\\block(align: center, tracking: 0.05em){~Title}\n\\block(align: center){Words.~}",
          unasked, unasked,
          "\\block(tracking: 0.05em){\\heading(level: 2){~Title}}\n\\heading(level: 2){Words.~}",
          "\\list{\n  \\item{\\block(tracking: 0.05em){~Title}}\n  \\item{Words.~}\n}", unasked,
          "\\quote{\\block(tracking: 0.05em){~Title}\nWords.~}"}},
        {"<\\quote{~Quoted.}\nWords.~>",
         {"\\quote(style: roomy){~Quoted.}\n\\block(roomy){Words.~}",
          "\\quote(align: center){~Quoted.}\n\\block(align: center){Words.~}", unasked, unasked,
          "\\quote{\\heading(level: 2){~Quoted.}}\n\\heading(level: 2){Words.~}",
          "\\list{\n  \\item{\\quote{~Quoted.}}\n  \\item{Words.~}\n}", unasked,
          "\\quote{~Quoted.}\n\\quote{Words.~}"}},
        /* An object in the line alone is a paragraph, which ends with it, not with its line: the
         * place after it is on the next one. */
        {"Words.\n\n<~\\rectangle(width: 1in, height: 0.3in, fill: gray)>\n\nMore.", {NULL}},
        {"\\block(tracking: 0.05em){Words.\n\n"
         "<~\\rectangle(width: 1in, height: 0.3in, fill: gray)>\n}",
         {NULL}},
        {"Words.\n\n<~\\rectangle(width: 1in, height: 0.3in, fill: gray)\n~>\nMore.",
         {unasked, "\\block(align: center){~\\rectangle(width: 1in, height: 0.3in, fill: gray)~}\n",
          unasked, unasked, unasked,
          "\\list{\n  \\item{~\\rectangle(width: 1in, height: 0.3in, fill: gray)~}\n}\n", unasked,
          "\\quote{~\\rectangle(width: 1in, height: 0.3in, fill: gray)~}\n"}},
        /* What holds no text of its own stays between, and an item's or a cell's text takes what
         * it can. */
        {"<~Words.\n\\figure{\\rectangle(width: 1in, height: 0.3in, fill: gray)}\nMore.~>",
         {"\\block(roomy){~Words.}\n"
          "\\figure{\\rectangle(width: 1in, height: 0.3in, fill: gray)}\n\\block(roomy){More.~}",
          "\\block(align: center){~Words.}\n"
          "\\figure{\\rectangle(width: 1in, height: 0.3in, fill: gray)}\n"
          "\\block(align: center){More.~}",
          unasked, unasked,
          "\\heading(level: 2){~Words.}\n"
          "\\figure{\\rectangle(width: 1in, height: 0.3in, fill: gray)}\n"
          "\\heading(level: 2){More.~}",
          "\\list{\n  \\item{~Words.}\n}\n"
          "\\figure{\\rectangle(width: 1in, height: 0.3in, fill: gray)}\n"
          "\\list{\n  \\item{More.~}\n}",
          unasked,
          "\\quote{~Words.\n\\figure{\\rectangle(width: 1in, height: 0.3in, fill: gray)}\n"
          "More.~}"}},
        {"<~Words.\n\\contents\nMore.~>",
         {"\\block(roomy){~Words.}\n\\contents\n\\block(roomy){More.~}",
          "\\block(align: center){~Words.}\n\\contents\n\\block(align: center){More.~}", unasked,
          unasked, "\\heading(level: 2){~Words.}\n\\contents\n\\heading(level: 2){More.~}",
          "\\list{\n  \\item{~Words.}\n}\n\\contents\n\\list{\n  \\item{More.~}\n}", unasked,
          "\\quote{~Words.\n\\contents\nMore.~}"}},
        {"<~Words.\n\\verbatim{let a = 1}\nMore.~>",
         {"\\block(roomy){~Words.}\n\\verbatim(style: roomy){let a = 1}\n\\block(roomy){More.~}",
          "\\block(align: center){~Words.}\n\\verbatim{let a = 1}\n\\block(align: center){More.~}",
          unasked, unasked,
          "\\heading(level: 2){~Words.}\n\\verbatim{let a = 1}\n\\heading(level: 2){More.~}",
          "\\list{\n  \\item{~Words.}\n  \\item{\\verbatim{let a = 1}}\n  \\item{More.~}\n}",
          unasked, "\\quote{~Words.\n\\verbatim{let a = 1}\nMore.~}"}},
        {"<~Words.\n\\table{\n  \\row{a | b}\n}\nMore.~>",
         {"\\block(roomy){~Words.}\n\\table{\n"
          "  \\row{\\cell(style: roomy){a} | \\cell(style: roomy){b}}\n}\n\\block(roomy){More.~}",
          "\\block(align: center){~Words.}\n\\table{\n"
          "  \\row{\\cell(align: center){a} | \\cell(align: center){b}}\n}\n"
          "\\block(align: center){More.~}",
          unasked, unasked,
          "\\heading(level: 2){~Words.}\n\\table{\n"
          "  \\row{\\cell{\\heading(level: 2){a}} | \\cell{\\heading(level: 2){b}}}\n}\n"
          "\\heading(level: 2){More.~}",
          "\\list{\n  \\item{~Words.}\n}\n\\table{\n"
          "  \\row{\\cell{\\list{\n    \\item{a}\n  }} | \\cell{\\list{\n    \\item{b}\n  }}}\n}\n"
          "\\list{\n  \\item{More.~}\n}",
          unasked, "\\quote{~Words.\n\\table{\n  \\row{a | b}\n}\nMore.~}"}},
        /* An equation takes no alignment of text; the text beside it does. */
        {"<~Words.\n\\equation{a + b}\nMore.~>",
         {"\\block(roomy){~Words.}\n\\equation{a + b}\n\\block(roomy){More.~}",
          "\\block(align: center){~Words.}\n\\equation{a + b}\n\\block(align: center){More.~}",
          "\\block(keep-together: true){~Words.}\n\\equation{a + b}\n"
          "\\block(keep-together: true){More.~}",
          unasked, "\\heading(level: 2){~Words.}\n\\equation{a + b}\n\\heading(level: 2){More.~}",
          "\\list{\n  \\item{~Words.}\n  \\item{\\equation{a + b}}\n  \\item{More.~}\n}", unasked,
          "\\quote{~Words.\n\\equation{a + b}\nMore.~}"}},
        /* Text right beside a list of its kind becomes an item of it. */
        {"<\\list{\n  \\item{Item.}\n}\n~Words.>",
         {unasked, unasked, unasked, unasked, unasked,
          "\\list{\n  \\item{Item.}\n  \\item{~Words.}\n}", unasked, unasked}},
        {"<Words.~\n\\list{\n  \\item{Item.}\n}>",
         {unasked, unasked, unasked, unasked, unasked,
          "\\list{\n  \\item{Words.~}\n  \\item{Item.}\n}", unasked, unasked}},
        {"<\\quote{Words\n~\\equation{a + b}\nmore.}>",
         {unasked, unasked, unasked, unasked, unasked, unasked, unasked,
          "Words\n~\\equation{a + b}\nmore."}},
        /* In a note, where a box is not drawn. */
        {"Text\\footnote{\\heading{Title}\n<~Words.>} more.", {[3] = refused}},
        {"Text\\footnote{<\\heading{~Title}\nWords.~>} more.",
         {"\\heading(style: roomy){~Title}\n\\block(roomy){Words.~}",
          "\\heading(align: center){~Title}\n\\block(align: center){Words.~}", unasked, refused,
          "\\heading(level: 2){~Title}\n\\heading(level: 2){Words.~}",
          "\\list{\n  \\item{\\heading{~Title}}\n  \\item{Words.~}\n}", unasked,
          "\\quote{\\heading{~Title}\nWords.~}"}},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        CHECK(paragraph_commands_at("t", cases[i].text, cases[i].made, &count));
    }
    session_native.math_font = plain;
    litryn_vector_destroy(&maths);
    printf("PASS %zu paragraph commands beside blocks take each paragraph by itself, Undo and Redo "
           "exact\n",
           count);
    return true;
}

/* The margin value is a story. A command at a caret or over its words
 * changes the paragraph in its braces and leaves every other key alone. */
static bool paragraph_commands_in_margins(void)
{
    static const char *const places[][3] = {
        {"\\paginate(t, header: {", "Words~.", "}){\nText.\n}\n"},
        {"\\paginate(t, footer: (first: {", "~Words.~", "}, rest: {Other.})){\nText.\n}\n"}};
    static const char setup[] =
        "\\style(basic, font-family: \"Tinos\")\n\\style(roomy, space-after: 12pt)\n"
        "\\document(style: basic, margin: 1.5in)\n";
    size_t count = 0;
    for (size_t i = 0; i < sizeof(places) / sizeof(*places); ++i)
    {
        char marked[512], source[512], expected[600];
        size_t at[2];
        snprintf(marked, sizeof(marked), "%s%s%s%s", setup, places[i][0], places[i][1],
                 places[i][2]);
        CHECK(unmarked(marked, source, sizeof(source), at));
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        litryn_u64 sequence = 1;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2393, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        for (size_t c = 0; c < sizeof(paragraph_commands) / sizeof(*paragraph_commands); ++c)
        {
            const paragraph_command *command = &paragraph_commands[c];
            snprintf(expected, sizeof(expected), "%s%s%s%s%s%s", setup, places[i][0], command->open,
                     places[i][1], command->close, places[i][2]);
            CHECK(paragraph_command_writes(session, &sequence, command, marked, expected, true));
            ++count;
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    printf("PASS %zu paragraph commands in headers and footers keep the selection and undo\n",
           count);
    return true;
}

/* An item, a cell, a quote or a \\block that holds another block beside a paragraph is not that
 * paragraph's own: what a command writes stands round the paragraph in it, and the rest keeps its
 * settings. */
static bool paragraph_commands_beside_blocks_in_scopes(void)
{
    static const char *const scopes[] = {
        "\\block(tracking: 0.05em){#}",
        "\\quote{#}",
        "\\list{\n  \\item{\n#}\n}",
        "\\list(kind: numbered){\n  \\item{\n#}\n}",
        "\\block(tracking: 0.05em){\n\\list{\n  \\item{\n#}\n}\n}",
        "\\table{\n  \\row{\\cell{\n#} | b}\n}",
        "Text\\footnote{\n#} more.",
        "Text\\endnote{\n#} more.\n\n\\endnotes",
    };
    static const char *const texts[] = {
        "<~Words.>\n\\heading{Title}",
        "\\heading{Title}\n<Words.~>",
        "\\quote{Quoted.}\n<~Words.~>",
        "<~Words.>\n\\verbatim{let a = 1}",
        "<~Words.>\n\\list(kind: numbered, start: 3){\n  \\item{Item.}\n}\nMore.",
        "\\contents\n<~Words.>",
        "<~Words.>\n\nMore.",
        "More.\n\n<~Words.~>",
    };
    size_t count = 0;
    char text[512];
    for (size_t k = 0; k < sizeof(scopes) / sizeof(*scopes); ++k)
    {
        /* An item is one of its list already, and a list touched becomes the other kind whole;
         * what stands in a quote leaves it; a box is not drawn in a note, nor in another box. */
        const bool item = strstr(scopes[k], "\\item"), note = strstr(scopes[k], "\\footnote");
        const bool quote = strstr(scopes[k], "\\quote");
        for (size_t i = 0; i < sizeof(texts) / sizeof(*texts); ++i)
        {
            const char *const made[8] = {[3] = note ? refused : NULL,
                                         [5] = item ? unasked : NULL,
                                         [6] =
                                             item || strstr(texts[i], "numbered") ? unasked : NULL,
                                         [7] = quote ? unasked : NULL};
            put_in(text, sizeof(text), scopes[k], texts[i]);
            CHECK(paragraph_commands_at("t", text, made, &count));
        }
    }
    /* The style a text is set in is not that of its one paragraph. */
    const char *const round[8] = {0};
    CHECK(paragraph_commands_at("t, text-style: basic", "<~Words.~>", round, &count));
    printf("PASS %zu paragraph commands beside blocks in one scope write round the paragraph\n",
           count);
    return true;
}

/* List at a heading, a quote, a \\block or code of an item takes the item out of its list, or
 * changes the list, as at the item's other text; a note's text in the item takes a list of its
 * own. */
static bool list_beside_item_blocks(void)
{
    static const struct
    {
        const char *text, *list, *numbered;
    } cases[] = {
        {"<\\list{\n  \\item{\\heading{~Title}}\n  \\item{More.}\n}>",
         "\\heading{~Title}\n\n\\list{\n  \\item{More.}\n}",
         "\\list(kind: numbered){\n  \\item{\\heading{~Title}}\n  \\item{More.}\n}"},
        {"<\\list{\n  \\item{\\block(align: center){~Words.} \\list{\n    \\item{More.}\n  }}\n}>",
         "\\block(align: center){~Words.} \\list{\n    \\item{More.}\n  }", unasked},
        {"<\\list{\n  \\item{\\verbatim{~x}}\n  \\item{More.}\n}>",
         "\\verbatim{~x}\n\n\\list{\n  \\item{More.}\n}",
         "\\list(kind: numbered){\n  \\item{\\verbatim{~x}}\n  \\item{More.}\n}"},
        {"<\\list(kind: numbered){\n  \\item{\\quote{Quoted.\n\n~Words.~}}\n}>",
         "\\list{\n  \\item{\\quote{Quoted.\n\n~Words.~}}\n}", "\\quote{Quoted.\n\n~Words.~}"},
        {"<\\list{\n  \\item{\\heading{~Title}}\n}\n\nMore.~>",
         "\\list{\n  \\item{\\heading{~Title}}\n  \\item{More.~}\n}",
         "\\list(kind: numbered){\n  \\item{\\heading{~Title}}\n  \\item{More.~}\n}"},
        {"\\list{\n  \\item{Words\\footnote{<~Note.>} more.}\n}",
         "\\list{\n    \\item{~Note.}\n  }", "\\list(kind: numbered){\n    \\item{~Note.}\n  }"},
    };

    size_t count = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        const char *const made[8] = {unasked, unasked,       unasked,           unasked,
                                     unasked, cases[i].list, cases[i].numbered, unasked};
        CHECK(paragraph_commands_at("t", cases[i].text, made, &count));
    }
    printf("PASS %zu lists asked at an item's blocks change the item\n", count);
    return true;
}

/* Words given to a declared command that returns inline text are a part of the line its call stands
 * in: a paragraph command on them, or on a line they start or end, changes the scope round the call
 * or is written round it. What a command is given beside other paragraphs, or makes blocks of,
 * changes inside its body. */
static bool paragraph_commands_on_given_words(void)
{
    static const struct
    {
        const char *text, *made[8]; /* As in paragraph_commands_beside_blocks. */
    } cases[] = {
        {"<\\marking{~Words.~}>", {NULL}},
        {"<\\both{~Words.~}>", {NULL}},
        {"<\\marking{\\strong{\\both{~Words~}}}>", {NULL}},
        {"<\\marking{~Kone} and more.>", {NULL}},
        {"<More and \\marking{Kone~}>", {NULL}},
        {"<\\marking{Kone}, ~more~, \\marking{kone}>", {NULL}},
        {"Text\\footnote{<\\marking{~Words~}>} more.",
         {[3] = refused}}, /* A box is not drawn in a note. */
        {"Text \\marking{and\\footnote{<\\marking{Words}, ~more.~>} more}.", {[3] = refused}},
        {"\\both{<~One.~>\n\nTwo.}", {NULL}},
        {"\\boxed{<~Words.~>}", {NULL}},
        {"<\\heading{\\marking{~Title~}}>",
         {"\\heading(style: roomy){\\marking{~Title~}}",
          "\\heading(align: center){\\marking{~Title~}}",
          "\\heading(keep-together: true){\\marking{~Title~}}",
          "\\heading(stroke: black){\\marking{~Title~}}", "\\heading(level: 2){\\marking{~Title~}}",
          "\\list{\n  \\item{\\heading{\\marking{~Title~}}}\n}",
          "\\list(kind: numbered){\n  \\item{\\heading{\\marking{~Title~}}}\n}",
          "\\quote{\\heading{\\marking{~Title~}}}"}},
        {"\\figure{\\rectangle(width: 1in, height: 0.3in, fill: gray)\n"
         "<\\caption{\\marking{~Words~}}>}",
         {"\\caption(style: roomy){\\marking{~Words~}}",
          "\\caption(align: center){\\marking{~Words~}}",
          "\\caption(keep-together: true){\\marking{~Words~}}",
          "\\caption(stroke: black){\\marking{~Words~}}", refused, refused, refused, refused}},
        {"<\\list{\n  \\item{\\marking{~Words~}}\n}>",
         {"\\list{\n  \\item(style: roomy){\\marking{~Words~}}\n}",
          "\\list{\n  \\item(align: center){\\marking{~Words~}}\n}",
          "\\list{\n  \\item(keep-together: true){\\marking{~Words~}}\n}",
          "\\list{\n  \\item(stroke: black){\\marking{~Words~}}\n}",
          "\\list{\n  \\item{\\heading(level: 2){\\marking{~Words~}}}\n}", "\\marking{~Words~}",
          "\\list(kind: numbered){\n  \\item{\\marking{~Words~}}\n}",
          "\\list{\n  \\item{\\quote{\\marking{~Words~}}}\n}"}},
        {"\\table{\n  \\row{<\\marking{~kone~}> | b}\n}",
         {"\\cell(style: roomy){\\marking{~kone~}}", "\\cell(align: center){\\marking{~kone~}}",
          "\\cell(keep-together: true){\\marking{~kone~}}", refused,
          "\\cell{\\heading(level: 2){\\marking{~kone~}}}",
          "\\cell{\\list{\n    \\item{\\marking{~kone~}}\n  }}",
          "\\cell{\\list(kind: numbered){\n    \\item{\\marking{~kone~}}\n  }}",
          "\\cell{\\quote{\\marking{~kone~}}}"}},
        {"\\table{\n  \\row{<\\cell(span: 2){\\marking{~kone~}}>}\n  \\row{a | b}\n}",
         {"\\cell(style: roomy, span: 2){\\marking{~kone~}}",
          "\\cell(align: center, span: 2){\\marking{~kone~}}",
          "\\cell(span: 2, keep-together: true){\\marking{~kone~}}", refused,
          "\\cell(span: 2){\\heading(level: 2){\\marking{~kone~}}}",
          "\\cell(span: 2){\\list{\n    \\item{\\marking{~kone~}}\n  }}",
          "\\cell(span: 2){\\list(kind: numbered){\n    \\item{\\marking{~kone~}}\n  }}",
          "\\cell(span: 2){\\quote{\\marking{~kone~}}}"}},
        {"<~Words.\n\n\\marking{Kone} stands.\n\nMore.~>",
         {"\\block(roomy){~Words.}\n\n\\block(roomy){\\marking{Kone} stands.}\n\n"
          "\\block(roomy){More.~}",
          "\\block(align: center){~Words.}\n\n\\block(align: center){\\marking{Kone} stands.}\n\n"
          "\\block(align: center){More.~}",
          unasked, unasked,
          "\\heading(level: 2){~Words.}\n\n\\heading(level: 2){\\marking{Kone} stands.}\n\n"
          "\\heading(level: 2){More.~}",
          "\\list{\n  \\item{~Words.}\n  \\item{\\marking{Kone} stands.}\n  \\item{More.~}\n}",
          unasked, NULL}},
        {"<\\heading{~Title}\n\n\\table{\n  \\row{\\marking{kone} | b~}\n}>",
         {unasked, unasked, unasked, unasked, unasked,
          "\\list{\n  \\item{\\heading{~Title}}\n}\n\n"
          "\\table{\n  \\row{\\cell{\\list{\n    \\item{\\marking{kone}}\n  }} | \\cell{\\list{\n"
          "    \\item{b~}\n  }}}\n}",
          unasked,
          "\\quote{\\heading{~Title}}\n\n"
          "\\table{\n  \\row{\\cell{\\quote{\\marking{kone}}} | \\cell{\\quote{b~}}}\n}"}},
    };

    size_t count = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        CHECK(paragraph_commands_at("t", cases[i].text, cases[i].made, &count));
    }
    printf("PASS %zu paragraph commands on words given to a declared command\n", count);
    return true;
}

/* paragraph_commands by its place in the table. */
enum
{
    STYLE,
    CENTRE,
    KEEP_TOGETHER,
    HEADING_2 = 4,
    LIST,
    NUMBERED,
    QUOTE
};

/* `command` at the marks of `before`, each of its allocations failing in turn, leaves the document,
 * its revision and its history as they were; none failing, it writes `after`. */
static bool paragraph_command_whole_or_not(litryn_editor_session *session,
                                           test_allocator_state *memory, litryn_u64 *sequence,
                                           const paragraph_command *command, const char *before,
                                           const char *after, size_t *failures)
{
    char source[1200], expected[1200];
    size_t at[2];
    litryn_editor_command c = command->given;
    litryn_editor_receipt receipt = {0};
    CHECK(unmarked(before, source, sizeof(source), at) &&
          unmarked(after, expected, sizeof(expected), at) &&
          marks_target(session, before, &c.target));
    c.revision = litryn_editor_session_state(session).revision;
    const litryn_source_history_info history = litryn_editor_session_history(session);
    size_t failed = 0;
    for (bool done = false; !done; failed += !done)
    {
        const size_t failing = memory->attempts + failed + 1;
        memory->fail_on_attempt = failing;
        c.sequence = (*sequence)++;
        const litryn_result r = litryn_editor_session_execute(session, &c, &receipt);
        const bool reached = memory->attempts >= failing;
        memory->fail_on_attempt = 0;
        const litryn_source_history_info kept = litryn_editor_session_history(session);
        done = r == LITRYN_OK && receipt.status == LITRYN_OK;
        CHECK(done || (reached && !receipt.update.committed && bytes_are(session, source) &&
                       litryn_editor_session_state(session).revision == c.revision &&
                       kept.steps == history.steps && kept.cursor == history.cursor));
    }
    CHECK(failed > 20 && receipt.update.committed && bytes_are(session, expected) &&
          litryn_editor_session_history(session).cursor == history.cursor + 1);
    *failures += failed;
    return true;
}

/* `text`, each `#` in it `word`, its lines ended with CRLF. */
static void crlf_lines(char *out, size_t room, const char *text, const char *word)
{
    char lines[1200];
    size_t length = 0;
    put_in(lines, sizeof(lines), text, word);
    out[0] = 0;
    for (const char *line = lines; *line;)
    {
        const size_t held = strcspn(line, "\n");
        length += (size_t)snprintf(out + length, room - length, "%.*s%s", (int)held, line,
                                   line[held] ? "\r\n" : "");
        line += held + (line[held] != 0);
    }
}

/* A paragraph command changes its own bytes alone, whatever stands beside them: a byte order mark,
 * CRLF line endings, options over several lines with comments among them, a style's name of 150
 * bytes, text a declared command is given. Asked again it changes nothing. One aimed at a state the
 * document has left is refused, and one that finds no memory for a step of its own leaves the
 * document as it was. */
static bool paragraph_commands_whole_or_not(void)
{
    static const struct
    {
        size_t command;             /* Of paragraph_commands. */
        const char *before, *after; /* `#` the name of the style the text has. */
    } cases[] = {
        {STYLE, "\\block(#){~Alpha \316\262eta.~}", "\\block(roomy){~Alpha \316\262eta.~}"},
        {STYLE, "\\block(\n-- [header]\n #, italic: true){\\strong{~Alpha} \316\262eta.~}",
         "\\block(\n-- [header]\n roomy, italic: true){\\strong{~Alpha} \316\262eta.~}"},
        {STYLE, "\\heading(\n  -- one\n  style: #){\\marking{~Alpha~} \316\262eta.}",
         "\\heading(\n  -- one\n  style: roomy){\\marking{~Alpha~} \316\262eta.}"},
        {CENTRE, "\\block(\n-- [header]\n #, align: end){\\marking{~Alpha \316\262eta.~}}",
         "\\block(\n-- [header]\n #, align: center){\\marking{~Alpha \316\262eta.~}}"},
    };

    static const char head[] =
        "\357\273\277-- keep\n\\command(marking, takes: inline){return doc.forward(body)}\n"
        "\\style(basic, font-family: \"Tinos\")\n\\style(#, font-size: 9pt)\n"
        "\\style(roomy, space-after: 12pt)\n\\document(style: basic)\n\\paginate(t){\n";
    static const char given[] = "\\marking{~Alpha \316\262eta.~}";
    const size_t rows = sizeof(cases) / sizeof(*cases);
    const size_t count = sizeof(paragraph_commands) / sizeof(*paragraph_commands);
    char names[2][151] = {"caption"};
    memset(names[1], 'c', 150);
    size_t made = 0, failures = 0;
    for (size_t i = 0; i < 2 * rows + count; ++i)
    {
        const bool plain = i >= 2 * rows;
        const char *const name = names[!plain && i % 2];
        const paragraph_command *const command =
            &paragraph_commands[plain ? i - 2 * rows : cases[i / 2].command];
        char round[300], form[1000], before[1200], after[1200], source[1200];
        size_t at[2];
        snprintf(round, sizeof(round), "%s%s%s", command->open, given, command->close);
        snprintf(form, sizeof(form), "%s%s\n}\n", head, plain ? given : cases[i / 2].before);
        crlf_lines(before, sizeof(before), form, name);
        snprintf(form, sizeof(form), "%s%s\n}\n", head, plain ? round : cases[i / 2].after);
        crlf_lines(after, sizeof(after), form, name);
        CHECK(unmarked(before, source, sizeof(source), at));
        test_allocator_state memory = {0};
        const litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        litryn_editor_receipt receipt;
        litryn_u64 sequence = 1;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2394, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        const litryn_editor_command trust = {
            .sequence = sequence++, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
        CHECK(litryn_editor_session_execute(session, &trust, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        litryn_editor_command stale = command->given;
        CHECK(marks_target(session, before, &stale.target));
        const litryn_u64 left = litryn_editor_session_state(session).revision;
        CHECK(paragraph_command_writes(session, &sequence, command, before, after, true));
        /* The bytes are the old state's again, its revision and its places are not. */
        const litryn_u64 revision = litryn_editor_session_state(session).revision;
        for (unsigned aim = 0; aim < 3; ++aim)
        {
            litryn_editor_command c = stale;
            CHECK(aim != 1 || marks_target(session, before, &c.target));
            c.revision = aim == 2 ? revision : left;
            c.sequence = sequence++;
            const litryn_source_history_info history = litryn_editor_session_history(session);
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_ERROR_REVISION_MISMATCH && !receipt.update.committed);
            CHECK(bytes_are(session, source) &&
                  litryn_editor_session_state(session).revision == revision &&
                  litryn_editor_session_history(session).cursor == history.cursor &&
                  litryn_editor_session_history(session).steps == history.steps);
        }
        CHECK(paragraph_command_whole_or_not(session, &memory, &sequence, command, before, after,
                                             &failures));
        if (command <= &paragraph_commands[KEEP_TOGETHER])
        {
            const litryn_u64 written = litryn_editor_session_state(session).revision;
            CHECK(given_at(session, &sequence, command, after, &receipt) &&
                  receipt.status == LITRYN_OK && !receipt.update.committed &&
                  litryn_editor_session_state(session).revision == written);
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
        ++made;
    }
    printf("PASS %zu paragraph commands write their own bytes alone, nothing when asked again, at "
           "a state that is gone, or with one of %zu allocations failing\n",
           made, failures);
    return true;
}

/* A document whose paginate holds `text` alone, its marks kept in `marked`, open in a session. */
static bool text_open(const char *text, char *marked, size_t room, test_allocator_state *memory,
                      litryn_editor_session **session)
{
    static const char head[] = "\\style(basic, font-family: \"Tinos\")\n"
                               "\\document(style: basic)\n\\paginate(t){\n";
    char source[900];
    size_t at[2];
    const litryn_live_policy policy = session_policy();
    snprintf(marked, room, "%s%s\n}\n", head, text);
    CHECK(unmarked(marked, source, sizeof(source), at) &&
          litryn_editor_session_create_with_files(test_allocator_make(memory), 2393, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  session) == LITRYN_OK);
    return true;
}

/* `command` given in a text that holds `before` alone writes `after`
 * (paragraph_command_writes), or, `after` NULL, is refused, naming `problem`. */
static bool command_alone_writes(const paragraph_command *command, const char *before,
                                 const char *after, unsigned problem)
{
    char marked[900], expected[900];
    test_allocator_state memory = {0};
    litryn_editor_session *session;
    litryn_u64 sequence = 1;
    CHECK(text_open(before, marked, sizeof(marked), &memory, &session));
    const size_t head = (size_t)(strstr(marked, before) - marked);
    snprintf(expected, sizeof(expected), "%.*s%s\n}\n", (int)head, marked, after ? after : "");
    CHECK(paragraph_command_writes(session, &sequence, command, marked, after ? expected : NULL,
                                   true));
    if (!after)
    {
        litryn_editor_receipt receipt;
        CHECK(given_at(session, &sequence, command, marked, &receipt) &&
              receipt.refusal_problem == problem);
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    return true;
}

/* What stands right beside a change reads as it did: a comment keeps its line, two hyphens that
 * come to start one are text still, and an item's literal text reads the same without its item. */
static bool lines_beside_commands(void)
{
    enum
    {
        UNCENTRED = QUOTE + 1
    };

    static const paragraph_command uncentred = {{.kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
                                                 .format_visual = true,
                                                 .composition_field = LITRYN_COMPOSITION_ALIGNMENT,
                                                 .composition_inherit = true},
                                                "Centre taken back",
                                                ""};

    static const struct
    {
        unsigned command;
        const char *before, *after;
    } cases[] = {
        {QUOTE, "\\block(leading: 2em){~A.} -- B.",
         "\\quote{\\block(leading: 2em){~A.}}\n\n\\-- B."},
        {LIST, "\\block(leading: 2em){~A.}-- B.",
         "\\list{\n  \\item{\\block(leading: 2em){~A.}}\n}\n\n\\-- B."},
        {LIST, "\\block(leading: 2em){~A.} --B.",
         "\\list{\n  \\item{\\block(leading: 2em){~A.}}\n}\n\n--B."},
        {LIST, "\\list{\\item{~-- A.}}", "~\\-- A."},
        {LIST, "\\list{\n  \\item{A.}\n  \\item{~-- B.}\n}",
         "\\list{\n  \\item{A.}\n}\n\n~\\-- B."},
        {LIST, "\\quote{\\list{\\item{\n  -- A note.\n  ~A.\n}}}",
         "\\quote{\n  -- A note.\n  ~A.}"},
        {LIST, "\\quote{\\list{\\item{~A.\n  -- A note.\n}}}", "\\quote{~A.\n  -- A note.\n}"},
        {LIST, "\\list{\n  \\item{\n    ~A.\n  }\n}\nB.", "~A.\n\nB."},
        {LIST, "\\list{\n  \\item{~A.}\n  -- A note.\n}\nB.", "~A.\n-- A note.\n\nB."},
        {LIST, "\\list{\n  \\item{~A.}\n\n  -- A note.\n} B.", "~A.\n-- A note.\n\nB."},
        {LIST, "B.\n\\list{\n  -- A note.\n  \\item{~A.}\n}", "B.\n\n-- A note.\n~A."},
        {LIST, "B.\\list{\n  -- A note.\n  \\item{~A.}\n}", "B.\n\n-- A note.\n~A."},
        {LIST, "\\list{\\item[[~a {b} \\c|\n\n  -- d]]}", "~a \\{b\\} \\\\c|\n  \\-- d"},
        {LIST, "\\list{\\item(align: center)[[~{a}]]}", "\\block(align: center){~\\{a\\}}"},
        {LIST, "\\list{\\item[[~-- A.]]}", "~\\-- A."},
        {UNCENTRED, "\\block(align: center)[[~a {b}]]", "~a \\{b\\}"},
        /* The group's text on lines of its own. */
        {LIST, "\\list{\\item[[\n  ~-- A.\n]]\n\\item{B.}}", "~\\-- A.\n\n\\list{\\item{B.}}"},
        {QUOTE, "\\quote[=[\n  ~a [[b]]\n]=]", "~a [[b]]"},
        {UNCENTRED, "\\block(align: center)[[\n  ~a {b}\n]]", "~a \\{b\\}"},
        {UNCENTRED, "\\quote{\\block(align: center){\n  -- A note.\n  ~A.}}",
         "\\quote{\n  -- A note.\n  ~A.}"},
        {UNCENTRED, "\\quote{\\block(align: center){~A.\n  -- A note.\n}}",
         "\\quote{~A.\n  -- A note.\n}"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        CHECK(command_alone_writes(
            cases[i].command == UNCENTRED ? &uncentred : &paragraph_commands[cases[i].command],
            cases[i].before, cases[i].after, 0));
    }
    puts("PASS comments, two hyphens and literal text beside a paragraph command read as they did");
    return true;
}

/* A paragraph that is all an item or a cell holds is made a heading, a list or a quote inside it,
 * a bare cell's in a \\cell of its own: in each spelling of the cell and with its options kept, an
 * unrelated problem beside it no matter. Literal text takes none, and a turned cell no list. */
static bool kinds_in_items_and_cells(void)
{
    enum
    {
        TURNED = 3155
    };

    static const struct
    {
        unsigned command;
        const char *before, *after;
        unsigned problem;
    } cases[] = {
        {HEADING_2, "\\list{\n  \\item{~One.}\n  \\item{Two.}\n}",
         "\\list{\n  \\item{\\heading(level: 2){~One.}}\n  \\item{Two.}\n}", 0},
        {HEADING_2, "\\list{\\item(marker: \"x\"){ ~One. -- same\n}}",
         "\\list{\\item(marker: \"x\"){ \\heading(level: 2){~One. -- same}\n}}", 0},
        {QUOTE, "\\list(kind: numbered){\n  \\item{One.}\n  \\item{~Two.}\n}",
         "\\list(kind: numbered){\n  \\item{One.}\n  \\item{\\quote{~Two.}}\n}", 0},
        {QUOTE, "\\list{\n  \\item{~One.\n    \\list{\n      \\item{Two.~}\n    }}\n}",
         "\\list{\n  \\item{\\quote{~One.\n    \\list{\n      \\item{Two.~}\n    }}}\n}", 0},
        {HEADING_2, "\\table{\n  \\row{One. | \\strong{~Two.} | \\cell{Three.}}\n}",
         "\\table{\n  \\row{One. | \\cell{\\heading(level: 2){\\strong{~Two.}}} | "
         "\\cell{Three.}}\n}",
         0},
        {LIST, "\\table{\n  \\row{\n    One.\n    -- a note\n    | ~Two.\n  }\n}",
         "\\table{\n  \\row{\n    One.\n    -- a note\n    | \\cell{\\list{\n      \\item{~Two.}\n "
         "   }}\n  }\n}",
         0},
        {NUMBERED, "\\table{\\row{\\cell(align: end) {~One.}|Two.}}",
         "\\table{\\row{\\cell(align: end) {\\list(kind: numbered){\n  \\item{~One.}\n}}|Two.}}",
         0},
        {LIST, "\\table{\n  \\row{\\cell{~One.\n\n    Two.~} | Three.}\n}",
         "\\table{\n  \\row{\\cell{\\list{\n    \\item{~One.}\n    \\item{Two.~}\n  }} | "
         "Three.}\n}",
         0},
        {QUOTE, "\\table{\n  \\row{~One. | \\cell{Two.\n\n    Three.~}}\n}",
         "\\table{\n  \\row{\\cell{\\quote{~One.}} | \\cell{\\quote{Two.\n\n    Three.~}}}\n}", 0},
        {LIST, "\\table{\n  \\row{~One. | \\nosuch{Two.}}\n}",
         "\\table{\n  \\row{\\cell{\\list{\n    \\item{~One.}\n  }} | \\nosuch{Two.}}\n}", 0},
        {LIST, "\\table{\n  \\row{\\cell{\\list{\\item{~One.}}} | Two.}\n}",
         "\\table{\n  \\row{\\cell{~One.} | Two.}\n}", 0},
        /* The switches leave what the other one, or a heading, has written there. */
        {LIST, "\\list{\n  \\item{\\heading(level: 2){~One.}}\n}", "\\heading(level: 2){~One.}", 0},
        {LIST, "\\list{\n  \\item{\\quote{~One.}}\n}", "\\quote{~One.}", 0},
        {QUOTE, "\\list{\n  \\item{\\quote{~One.}}\n}", "\\list{\n  \\item{~One.}\n}", 0},
        {HEADING_2, "\\list{\\item[[~One.]]}", "\\list{\\item{\\heading(level: 2){~One.}}}", 0},
        {QUOTE, "\\list{\\item[[~a {b}]]}", "\\list{\\item{\\quote{~a \\{b\\}}}}", 0},
        {LIST, "\\table{\\row{\\cell[[~One.]]|Two.}}",
         "\\table{\\row{\\cell{\\list{\n  \\item{~One.}\n}}|Two.}}", 0},
        {HEADING_2, "\\table{\\row{\\cell(rotation: 90deg){~One.}|Two.}}",
         "\\table{\\row{\\cell(rotation: 90deg){\\heading(level: 2){~One.}}|Two.}}", 0},
        {LIST, "\\table{\\row{\\cell(rotation: 90deg){~One.}|Two.}}", NULL, TURNED},
        {NUMBERED, "\\table{\\row{\\cell(rotation: 180deg){~One.}|Two.}}", NULL, TURNED},
        {LIST, "\\table{\\row{\\cell(rotation: 90deg){~One.}|Two.~}}",
         "\\table{\\row{\\cell(rotation: 90deg){~One.}|\\cell{\\list{\n  \\item{Two.~}\n}}}}", 0},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        CHECK(command_alone_writes(&paragraph_commands[cases[i].command], cases[i].before,
                                   cases[i].after, cases[i].problem));
    }
    puts("PASS headings, lists and quotes are written in the item or the cell a paragraph is all "
         "of");
    return true;
}

/* Quote where every paragraph stands in one takes the innermost round each away, options and all,
 * its text left as it was written, its lines out as far as the quote stood in; where some stand in
 * none, those are quoted, in as few quotes as hold them. */
static bool quote_is_a_switch(void)
{
    static const char *const cases[][2] = {
        {"\\quote{~One.}", "~One."},
        {"\\quote(indent-after: false, align: center)\n{ ~One. }", "~One."},
        {"  \\quote{\n    ~One.\n\n    Two.\n      -- deep\n    Three.\n  }\n\nFour.",
         "  ~One.\n\n  Two.\n    -- deep\n  Three.\n\nFour."},
        {"\\quote{\n  ~One.\n  \\verbatim{\n    x\n  y\n  }\n}",
         "~One.\n\\verbatim{\n    x\n  y\n}"},
        {"Three.\n\\quote{~One.}\nTwo.", "Three.\n\n~One.\n\nTwo."},
        {"\\heading{Three}\n\\quote{~One.}\n\\heading{Two}",
         "\\heading{Three}\n~One.\n\\heading{Two}"},
        {"\\quote{~One.}\n\\quote{Two.~}", "~One.\n\nTwo.~"},
        {"\\quote{\n  One.\n  \\quote{\n    ~Two.\n\n    Three.\n  }\n  Four.\n}",
         "\\quote{\n  One.\n\n  ~Two.\n\n  Three.\n\n  Four.\n}"},
        {"\\quote{\n  ~One.\n  \\quote{\n    Two.\n  }\n  Three.~\n}", "~One.\n\nTwo.\n\nThree.~"},
        {"\\quote[[~One {a} \\b\n\n-- c]]", "~One \\{a\\} \\\\b\n\\-- c"},
        {"\\quote{\n  -- first\n  ~One.\n  -- last\n}", "-- first\n~One.\n-- last"},
        {"\\quote{\\block(align: center){~One.}}", "\\block(align: center){~One.}"},
        {"\\quote{\\list{\n  \\item{~One.}\n  \\item{Two.}\n}}",
         "\\list{\n  \\item{~One.}\n  \\item{Two.}\n}"},
        {"Text\\footnote{\\quote{~One.}} more.", "Text\\footnote{~One.} more."},
        {"\\quote{~One.}\n\n\\nosuch{Two.}", "~One.\n\n\\nosuch{Two.}"},
        /* From inside its code. */
        {"\\quote{\n  One.\n  \\verbatim{\n    ~x\n  }\n}", "One.\n\\verbatim{\n    ~x\n}"},
        /* Some in none. */
        {"~One.\n\n\\quote{Two.}\n\nThree.~",
         "\\quote{~One.}\n\n\\quote{Two.}\n\n\\quote{Three.~}"},
        {"~One.\n\n\\list{\n  \\item{Two.}\n  \\item{Three.~}\n}",
         "\\quote{~One.\n\n\\list{\n  \\item{Two.}\n  \\item{Three.~}\n}}"},
        {"~One.\n\n\\list{\n  \\item{Two.~}\n  \\item{Three.}\n}",
         "\\quote{~One.}\n\n\\list{\n  \\item{\\quote{Two.~}}\n  \\item{Three.}\n}"},
        {"\\list{\n  \\item{One.}\n  \\item{~Two.}\n}\n\nThree.~",
         "\\list{\n  \\item{One.}\n  \\item{\\quote{~Two.}}\n}\n\n\\quote{Three.~}"},
        {"\\list{\n  \\item{~One.}\n  \\item{Two.~}\n}",
         "\\quote{\\list{\n  \\item{~One.}\n  \\item{Two.~}\n}}"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        CHECK(command_alone_writes(&paragraph_commands[QUOTE], cases[i][0], cases[i][1], 0));
    }
    puts("PASS Quote is a switch: it takes a paragraph's quote away, and quotes what stands in "
         "none");
    return true;
}

/* Body Text takes away the heading, the title or the author each paragraph is, or the innermost
 * quote it stands in, options and all, its text left as it was written and a paragraph still; it
 * writes nothing where they have none, and a heading with a name, which references may use, keeps
 * it, refused by that name where nothing else is to be taken away. */
static bool body_text_takes_headings_and_quotes(void)
{
    static const paragraph_command body = {{.kind = LITRYN_EDITOR_PARAGRAPH_KIND,
                                            .format_visual = true,
                                            .paragraph_kind = LITRYN_LIVE_KIND_BODY},
                                           "Body Text",
                                           ""};
    static const char *const cases[][2] = {
        {"\\heading{~One}\n\nTwo.", "~One\n\nTwo."},
        {"One.\n\n\\heading(level: 2, align: center){Two \\strong{~words~}}\n\nThree.",
         "One.\n\nTwo \\strong{~words~}\n\nThree."},
        {"\\heading{~One}\n\nTwo.\n\n\\heading(level: 2){Three}\n\n\\quote{Four.~}",
         "~One\n\nTwo.\n\nThree\n\nFour.~"},
        {"\\quote{One.\n\n~Two.}", "One.\n\n~Two."},
        {"One.\n\n\\quote(align: center){\n  ~Two.\n    -- deep\n\n  Three.\n}\n\nFour.",
         "One.\n\n~Two.\n  -- deep\n\nThree.\n\nFour."},
        {"\\quote{One.\n\n\\quote{~Two.}}", "\\quote{One.\n\n~Two.}"},
        {"\\quote{\\heading{~One}}", "\\quote{~One}"},
        {"\\quote{One.\n\n\\verbatim{~x}}", "One.\n\n\\verbatim{~x}"},
        {"\\title{~One}\n\\author{Two}", "~One\n\\author{Two}"},
        {"\\title{One}\n\\author(align: end){~Two}\n\nThree.", "\\title{One}\n~Two\n\nThree."},
        /* Beside what no blank line parts it from. */
        {"One.\n  \\heading{~Two}\nThree.", "One.\n\n  ~Two\n\nThree."},
        {"One.\\heading{~Two}Three.", "One.\n\n~Two\n\nThree."},
        {"\\heading{One}\n\\heading{~Two}\n\\list{\\item{Three.}}",
         "\\heading{One}\n~Two\n\n\\list{\\item{Three.}}"},
        /* In what holds paragraphs. */
        {"\\list{\n  \\item{\\heading{~One}}\n}", "\\list{\n  \\item{~One}\n}"},
        {"\\table{\n  \\row{\\cell{\\heading{~One}} | Two.}\n}",
         "\\table{\n  \\row{\\cell{~One} | Two.}\n}"},
        {"\\block(align: center){\\heading{~One}}", "\\block(align: center){~One}"},
        {"One\\footnote{\\quote{~A note.}}.", "One\\footnote{~A note.}."},
        /* Literal text, and what would come to start its line. */
        {"\\heading[=[~a {b} \\c]=]", "~a \\{b\\} \\\\c"},
        {"One.\\heading{~-- Two}", "One.\n\n~\\-- Two"},
        /* Beside a problem, and a heading that keeps its name. */
        {"\\heading{~One}\n\n\\nosuch{Two.}", "~One\n\n\\nosuch{Two.}"},
        {"\\heading(one){~One}\n\n\\heading{Two~}", "\\heading(one){~One}\n\nTwo~"},
    };
    static const char *const already[] = {
        "~One.",
        "\\list{\n  \\item{~One.}\n}",
        "\\table{\\row{~One. | Two.}}",
        "One\\footnote{~A note.}.",
        "\\heading{One}\n\n~Two.\n\nThree.~",
    };
    static const char *const named[] = {
        "\\heading(one){~One}",
        "\\heading(level: 2, id: one){~One}",
        "\\heading(level: 2, -- a note\n id : one){~One~}",
        "\\heading(one){~One}\n\n\\heading(two){Two~}",
        "\\heading(one){~One}\n\nTwo.~",
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        CHECK(command_alone_writes(&body, cases[i][0], cases[i][1], 0));
    }
    const size_t kept = sizeof(already) / sizeof(*already);
    for (size_t i = 0; i < kept + sizeof(named) / sizeof(*named); ++i)
    {
        const bool refused_here = i >= kept;
        char marked[900], source[900];
        size_t at[2];
        test_allocator_state memory = {0};
        litryn_editor_session *session;
        litryn_u64 sequence = 1;
        litryn_editor_receipt receipt;
        CHECK(text_open(refused_here ? named[i - kept] : already[i], marked, sizeof(marked),
                        &memory, &session) &&
              unmarked(marked, source, sizeof(source), at) &&
              given_at(session, &sequence, &body, marked, &receipt));
        CHECK((receipt.status == LITRYN_OK) != refused_here && !receipt.update.committed &&
              receipt.edit_refusal == (refused_here ? LITRYN_LIVE_EDIT_REFUSAL_HEADING_NAMED
                                                    : LITRYN_LIVE_EDIT_REFUSAL_NONE) &&
              bytes_are(session, source) && litryn_editor_session_history(session).steps == 0);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS Body Text takes a paragraph out of its heading or its quote; a heading with a name "
         "keeps it");
    return true;
}

/* `text` with `open` and `close` in place of each `<` and `>`. */
static void put_round(char *out, size_t room, const char *text, const char *open, const char *close)
{
    size_t length = 0;
    out[0] = 0;
    for (; *text; ++text)
    {
        const char one[2] = {*text, 0};
        length += (size_t)snprintf(out + length, room - length, "%s",
                                   *text == '<'   ? open
                                   : *text == '>' ? close
                                                  : one);
    }
}

/* Every command over paragraphs goes by those the selection takes, on the page and in Source
 * (EDITING "Properties over a selection"): a last one it only touches at its start is left alone,
 * one alone takes the command from no more than its start, and notes are left as they are but by a
 * selection within one. */
static bool paragraphs_a_selection_takes(void)
{
    static const struct
    {
        const char *text;         /* `<` and `>` round each paragraph taken. */
        const char *list, *quote; /* What those write, NULL where they stand round it so too. */
        bool blank;               /* It holds no text, and so nothing in Source. */
    } cases[] = {
        {"<~One.>\n\n<Two.>\n\n~Three.", "\\list{\n  \\item{~One.}\n  \\item{Two.}\n}\n\n~Three.",
         "\\quote{~One.\n\nTwo.}\n\n~Three.", false},
        {"One.\n\n<Two.~>\n\n~Three.", NULL, NULL, true},
        {"<~One.>\n\n\\heading{~Two.}\n\nThree.", NULL, NULL, false},
        {"One.\n\n<~Two.>\n\nThree.", NULL, NULL, false},
        /* A note goes with its mark; the notes set between two paragraphs part a list. */
        {"One.\n\n<~Two\\footnote{A note.}.~>\n\nThree.", NULL, NULL, false},
        {"<~One\\endnote{A note.}.>\n\n\\endnotes\n\n<Two.~>",
         "\\list{\n  \\item{~One\\endnote{A note.}.}\n}\n\n\\endnotes\n\n\\list{\n  "
         "\\item{Two.~}\n}",
         "\\quote{~One\\endnote{A note.}.\n\n\\endnotes\n\nTwo.~}", false},
        {"One\\footnote{<~A note.~>}.\n\nTwo.", NULL, NULL, false},
        {"One\\endnote{<~A note.~>}.\n\n\\endnotes\n\nTwo.", NULL, NULL, false},
        {"One\\footnote{<~A note.>\n\n<Its second.>\n\n~Its third.}.\n\nTwo.",
         "One\\footnote{\\list{\n  \\item{~A note.}\n  \\item{Its second.}\n}\n\n~Its "
         "third.}.\n\nTwo.",
         "One\\footnote{\\quote{~A note.\n\nIts second.}\n\n~Its third.}.\n\nTwo.", false},
    };

    static const size_t commands[] = {CENTRE, KEEP_TOGETHER, HEADING_2, LIST, QUOTE};
    size_t made = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        char before[400], after[600], marked[900];
        size_t taken = 0;
        test_allocator_state memory = {0};
        litryn_editor_session *session;
        litryn_live_edit_target target;
        litryn_editor_composition_state state;
        for (const char *b = cases[i].text; *b; ++b)
        {
            taken += *b == '<';
        }
        put_round(before, sizeof(before), cases[i].text, "", "");
        CHECK(text_open(before, marked, sizeof(marked), &memory, &session) &&
              marks_target(session, marked, &target) &&
              litryn_editor_session_paragraph_settings(session, target, &state) == LITRYN_OK &&
              state.paragraphs == taken);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
        for (size_t c = 0; c < sizeof(commands) / sizeof(*commands); ++c)
        {
            paragraph_command command = paragraph_commands[commands[c]];
            const char *const other = commands[c] == LIST    ? cases[i].list
                                      : commands[c] == QUOTE ? cases[i].quote
                                                             : NULL;
            put_round(after, sizeof(after), other ? other : cases[i].text, command.open,
                      command.close);
            CHECK(command_alone_writes(&command, before, after, 0));
            ++made;
            /* What a paragraph is set in is given to a page's selection alone. */
            if (commands[c] >= HEADING_2)
            {
                command.given.format_visual = false;
                CHECK(command_alone_writes(&command, before, cases[i].blank ? NULL : after, 0));
                ++made;
            }
        }
    }
    /* What takes no more than an empty paragraph is the caret in it. */
    for (size_t c = 0; c < sizeof(commands) / sizeof(*commands); ++c)
    {
        const paragraph_command *const command = &paragraph_commands[commands[c]];
        char after[600];
        put_round(after, sizeof(after), "One.\n\n<~>\n\nTwo.", command->open, command->close);
        CHECK(command_alone_writes(command, "One.\n\n~\\blankline\n\n~Two.", after, 0));
        ++made;
    }
    /* A format in Source, too, leaves a note as it is. */
    static const paragraph_command bold = {{.kind = LITRYN_EDITOR_SET_FORMAT,
                                            .wrapper = LITRYN_AUTHORED_WRAPPER_STRONG,
                                            .wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON},
                                           "\\strong{",
                                           "}"};
    CHECK(command_alone_writes(&bold, "~One\\footnote{A note.}.~\n\nTwo.",
                               "\\strong{~One\\footnote{A note.}.~}\n\nTwo.", 0));
    printf("PASS %zu commands over the paragraphs a selection takes\n", made);
    return true;
}

/* A heading made in an item or in a cell stands in the outline and in \\contents. */
static bool scoped_headings_are_listed(void)
{
    static const char *const texts[] = {
        "\\list{\n  \\item{~Found.}\n}",
        "\\table{\n  \\row{Words. | ~Found.}\n}",
    };
    for (size_t i = 0; i < sizeof(texts) / sizeof(*texts); ++i)
    {
        char marked[400], source[400];
        size_t at[2], shown[2] = {0};
        snprintf(marked, sizeof(marked),
                 "\\style(basic, font-family: \"Tinos\")\n\\document(style: basic)\n"
                 "\\paginate(t){\n\\contents\n\n%s\n}\n",
                 texts[i]);
        CHECK(unmarked(marked, source, sizeof(source), at));
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        litryn_editor_receipt receipt;
        litryn_u64 sequence = 1;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2394, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        for (unsigned made = 0; made < 2; ++made)
        {
            litryn_live_edit_target caret;
            litryn_live_snapshot snap;
            litryn_native_edit_view view;
            litryn_native_edit_stop stop;
            litryn_vector json = {0};
            CHECK(!made ||
                  (given_at(session, &sequence, &paragraph_commands[HEADING_2], marked, &receipt) &&
                   receipt.status == LITRYN_OK && receipt.update.committed));
            CHECK(ready(session) &&
                  byte_stop(session, made ? receipt.selection_from : at[0], &caret) &&
                  litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &view) == LITRYN_OK &&
                  litryn_native_edit_stop_get(snap.interaction, view.identity, caret.anchor,
                                              &stop) == LITRYN_OK);
            shown[made] = stop.logical;
            CHECK(litryn_editor_session_outline(session,
                                                litryn_editor_session_state(session).revision,
                                                1u << 20, &json) == LITRYN_OK &&
                  litryn_vector_append(&json, "", 1) == LITRYN_OK);
            CHECK((strstr(json.data, "\"title\":\"Found.\"") != NULL) == (made == 1));
            litryn_vector_destroy(&json);
        }
        /* Its title stands before it once more, in the contents. */
        CHECK(shown[1] >= shown[0] + strlen("Found."));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS a heading made in an item or a cell stands in the outline and the contents");
    return true;
}

/* The publication session's cases (ctest's litryn.publication_session.<subject>.K), in order:
 * editing composed with the native publication stack, each against a cold open. */
/* Text a declared command writes in the line its call stands in is a part of that line: a paragraph
 * that starts or ends in it, or has no other, takes every paragraph command, the call whole in what
 * is written. One of a block or a note the command makes with text of its own takes none. */
static bool paragraph_commands_beside_written_text(void)
{
#define REFUSED \
    { \
        refused, refused, refused, refused, refused, refused, refused, refused \
    }

    static const struct
    {
        const char *text, *made[8]; /* As in paragraph_commands_beside_blocks. */
    } cases[] = {
        {"<\\stamp ~Kone~>", {NULL}},
        {"<~Kone~ \\stamp>", {NULL}},
        {"<\\stamp()\\stamp, ~Kone~\\stamp\\stamp()>", {NULL}},
        {"<\\quoted{~Kone~}>", {NULL}},
        {"<\\quoted{~Kone~} and more \\marking{\\stamp}>", {NULL}},
        {"<\\marking{\\stamp ~Kone~}>", {NULL}},
        {"<\\marking{\\stamp} and ~Kone~>", {NULL}},
        {"<\\led{~Kone~}>", {NULL}},
        {"\\led{One.\n\n<~Two.~>}", {NULL}},
        {"\\led{<~One.~>\n\nTwo.}", REFUSED},
        {"\\titled{<~Words.~>}", REFUSED},
        {"Kone\\remark{<~Words~>} more.", REFUSED},
        {"<\\heading{\\stamp ~Title~ \\stamp}>",
         {"\\heading(style: roomy){\\stamp ~Title~ \\stamp}",
          "\\heading(align: center){\\stamp ~Title~ \\stamp}",
          "\\heading(keep-together: true){\\stamp ~Title~ \\stamp}",
          "\\heading(stroke: black){\\stamp ~Title~ \\stamp}",
          "\\heading(level: 2){\\stamp ~Title~ \\stamp}",
          "\\list{\n  \\item{\\heading{\\stamp ~Title~ \\stamp}}\n}",
          "\\list(kind: numbered){\n  \\item{\\heading{\\stamp ~Title~ \\stamp}}\n}",
          "\\quote{\\heading{\\stamp ~Title~ \\stamp}}"}},
        {"\\table{\n  \\row{<\\stamp ~kone~> | b}\n}",
         {"\\cell(style: roomy){\\stamp ~kone~}", "\\cell(align: center){\\stamp ~kone~}",
          "\\cell(keep-together: true){\\stamp ~kone~}", refused,
          "\\cell{\\heading(level: 2){\\stamp ~kone~}}",
          "\\cell{\\list{\n    \\item{\\stamp ~kone~}\n  }}",
          "\\cell{\\list(kind: numbered){\n    \\item{\\stamp ~kone~}\n  }}",
          "\\cell{\\quote{\\stamp ~kone~}}"}},
        {"<~One.\n\n\\stamp\n\n\\stamp, two.\n\n\\titled{Three.}\n\nFour \\stamp\n\nFive.~>",
         {"\\block(roomy){~One.}\n\n\\block(roomy){\\stamp}\n\n\\block(roomy){\\stamp, two.}\n\n"
          "\\titled{Three.}\n\n\\block(roomy){Four \\stamp}\n\n\\block(roomy){Five.~}",
          "\\block(align: center){~One.}\n\n\\block(align: center){\\stamp}\n\n"
          "\\block(align: center){\\stamp, two.}\n\n\\titled{Three.}\n\n"
          "\\block(align: center){Four \\stamp}\n\n\\block(align: center){Five.~}",
          unasked, unasked,
          "\\heading(level: 2){~One.}\n\n\\heading(level: 2){\\stamp}\n\n"
          "\\heading(level: 2){\\stamp, two.}\n\n\\titled{Three.}\n\n"
          "\\heading(level: 2){Four \\stamp}\n\n\\heading(level: 2){Five.~}",
          "\\list{\n  \\item{~One.}\n  \\item{\\stamp}\n  \\item{\\stamp, two.}\n}\n\n"
          "\\titled{Three.}\n\n\\list{\n  \\item{Four \\stamp}\n  \\item{Five.~}\n}",
          unasked,
          "\\quote{~One.\n\n\\stamp\n\n\\stamp, two.\n\n\\titled{Three.}\n\n"
          "Four \\stamp\n\nFive.~}"}},
    };

#undef REFUSED
    size_t count = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        CHECK(paragraph_commands_at("t", cases[i].text, cases[i].made, &count));
    }
    printf("PASS %zu paragraph commands beside text a declared command writes\n", count);
    return true;
}

static bool publication_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(heading_composition_editing());
    SESSION_CASE(item_caption_composition_editing());
    SESSION_CASE(cell_composition_editing());
    SESSION_CASE(bare_cell_forms());
    SESSION_CASE(row_line_cell_edits());
    SESSION_CASE(row_line_endings_live());
    SESSION_CASE(tables_example_cell_controls());
    SESSION_CASE(cell_edges_and_formats());
    SESSION_CASE(paragraph_commands_beside_inline_commands());
    SESSION_CASE(paragraph_commands_beside_blocks());
    SESSION_CASE(paragraph_commands_beside_blocks_in_scopes());
    SESSION_CASE(paragraph_commands_in_margins());
    SESSION_CASE(list_beside_item_blocks());
    SESSION_CASE(paragraph_commands_on_given_words());
    SESSION_CASE(paragraph_commands_whole_or_not());
    SESSION_CASE(paragraph_commands_beside_written_text());
    SESSION_CASE(lines_beside_commands());
    SESSION_CASE(kinds_in_items_and_cells());
    SESSION_CASE(quote_is_a_switch());
    SESSION_CASE(body_text_takes_headings_and_quotes());
    SESSION_CASE(scoped_headings_are_listed());
    SESSION_CASE(paragraphs_a_selection_takes());
    return passed;
}

#undef SESSION_CASE

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    if (argc == 2 && !strcmp(argv[1], "--paragraph-scopes"))
    {
        /* The paragraph controls on elements' own scopes alone, as the full run also runs them. */
        const bool passed =
            heading_composition_editing() && item_caption_composition_editing() &&
            cell_composition_editing() && bare_cell_forms() && row_line_cell_edits() &&
            row_line_endings_live() && tables_example_cell_controls() && cell_edges_and_formats() &&
            paragraph_commands_beside_inline_commands() && paragraph_commands_beside_blocks() &&
            paragraph_commands_beside_blocks_in_scopes() && paragraph_commands_in_margins() &&
            list_beside_item_blocks() && paragraph_commands_on_given_words() &&
            paragraph_commands_whole_or_not() && paragraph_commands_beside_written_text() &&
            lines_beside_commands() && kinds_in_items_and_cells() && quote_is_a_switch() &&
            body_text_takes_headings_and_quotes() && scoped_headings_are_listed() &&
            paragraphs_a_selection_takes();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    return run_case_lists(argc, argv, NULL, publication_cases, &fonts);
}
