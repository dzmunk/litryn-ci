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
        {20, "\\item(composer: line){Outer", "\\item(align: center, composer: line){Outer", NULL},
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
     * are all of theirs, as a \block's are. Refused, the bytes kept: a paragraph a script opens and
     * closes with its own text round forwarded text (`Note: Noted end`), whose first and last
     * carets are not its edges: only a caption's or a numbered heading's own label may stand before
     * its first caret. */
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
         * text, and the plain paragraph after them; what each is written as, composed and styled,
         * NULL where it refuses. */
        static const struct
        {
            size_t at;
            const char *written[2];
        } places[] = {
            {3, {"\\item{\\block(composer: line){Aa}\n\nBb}", "\\item{\\block(lead){Aa}\n\nBb}"}},
            {6, {"\\item{Aa\n\n\\block(composer: line){Bb}}", "\\item{Aa\n\n\\block(lead){Bb}}"}},
            {13, {NULL, NULL}},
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
                CHECK((receipt.status == LITRYN_OK && receipt.update.committed) == !!written);
                if (!written)
                {
                    CHECK(bytes_are(session, made));
                    continue;
                }
                CHECK(session_holds(session, written));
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
    {{.kind = LITRYN_EDITOR_PARAGRAPH_STYLE, .style = "roomy"}, "\\block(roomy){", "}"},
    {{.kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
      .composition_field = LITRYN_COMPOSITION_ALIGNMENT,
      .composition_amount = 2},
     "\\block(align: center){",
     "}"},
    {{.kind = LITRYN_EDITOR_PARAGRAPH_FIELDS,
      .furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
      .frame_fields = 2,
      .paragraph_field = LITRYN_PUBLISHING_KEEP_TOGETHER,
      .paragraph_choice = 1,
      .paragraph_length = {{0, 1, false}, {0, 1, false}}},
     "\\block(keep-together: true){",
     "}"},
    {{.kind = LITRYN_EDITOR_PARAGRAPH_FIELDS, .furniture_field = LITRYN_LIVE_PARAGRAPH_BOX_ON},
     "\\block(stroke: black){",
     "}"},
    {{.kind = LITRYN_EDITOR_PARAGRAPH_KIND, .level = 2}, "\\heading(level: 2){", "}"},
    {{.kind = LITRYN_EDITOR_PARAGRAPH_KIND, .paragraph_kind = LITRYN_LIVE_KIND_LIST},
     "\\list{\n  \\item{",
     "}\n}"},
    {{.kind = LITRYN_EDITOR_PARAGRAPH_KIND, .paragraph_kind = LITRYN_LIVE_KIND_NUMBERED},
     "\\list(kind: numbered){\n  \\item{",
     "}\n}"},
    {{.kind = LITRYN_EDITOR_PARAGRAPH_KIND, .paragraph_kind = LITRYN_LIVE_KIND_QUOTE},
     "\\quote{",
     "}"},
};

/* The command given at the page's selection from source byte `from` to `to`, a caret where they are
 * one, writes `expected` in place of `source`, and Undo gives the first bytes back. */
static bool paragraph_command_writes(litryn_editor_session *session, litryn_u64 *sequence,
                                     const paragraph_command *command, size_t from, size_t to,
                                     const char *source, const char *expected, bool cold)
{
    litryn_live_edit_target start, end, target;
    litryn_live_report report;
    litryn_editor_receipt receipt;
    CHECK(ready(session) && byte_stop(session, from, &start) && byte_stop(session, to, &end) &&
          target_of(session, start.anchor, end.anchor, &target));
    litryn_editor_command c = command->given;
    c.format_visual = true;
    c.target = target;
    c.sequence = (*sequence)++;
    c.revision = litryn_editor_session_state(session).revision;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
    if (receipt.status != LITRYN_OK)
    {
        fprintf(stderr, "%s refused, reason %u, at %zu-%zu of\n%s", command->open,
                (unsigned)receipt.format.reason, from, to, source);
    }
    CHECK(receipt.status == LITRYN_OK && receipt.update.committed && bytes_are(session, expected));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(!cold || same_as_cold(session, true, &report));
    const litryn_editor_command undo = {.sequence = (*sequence)++,
                                        .revision = litryn_editor_session_state(session).revision,
                                        .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && bytes_are(session, source));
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
            char text[256] = "", source[1024], expected[1200];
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
            const size_t at = sizeof(before) - 1;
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
                snprintf(expected, sizeof(expected), "%s%s%s%s%s", before, command->open, text,
                         command->close, after);
                const size_t ends[][2] = {
                    {letters[0], letters[0]}, {letters[1], letters[1]}, {letters[0], letters[1]}};
                for (size_t e = 0; e < sizeof(ends) / sizeof(*ends); ++e, ++made)
                {
                    CHECK(paragraph_command_writes(session, &sequence, command, at + ends[e][0],
                                                   at + ends[e][1], source, expected,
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

/* The publication session's cases (ctest's litryn.publication_session.<subject>.K), in order:
 * editing composed with the native publication stack, each against a cold open. */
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
        const bool passed = heading_composition_editing() && item_caption_composition_editing() &&
                            cell_composition_editing() && bare_cell_forms() &&
                            row_line_cell_edits() && row_line_endings_live() &&
                            tables_example_cell_controls() && cell_edges_and_formats() &&
                            paragraph_commands_beside_inline_commands();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    return run_case_lists(argc, argv, NULL, publication_cases, &fonts);
}
