/* Character and document styles: writers, OpenType features, tracking, fonts, paint, effects. */
#include "test_editor_session.h"

#include "pdf_streams.h"
#include "publication_compile.h"
#include "test_session_families.h"
#include <ctype.h>

/* Every style writer edits a flat style in place: each change composes, and Undo
 * returns the exact bytes. */
static bool flat_style_writers(void)
{
    static const char source[] = "\\style(body)\n"
                                 "\\paginate(s){\\block(body){A paragraph of text.}}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1938, &policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK);
    litryn_editor_command c[4] = {
        {.kind = LITRYN_EDITOR_STYLE_PROPERTY,
         .property = {.field = LITRYN_PRESENTATION_SIZE,
                      .size = {.absolute = {1, 6, false}, .em = {0, 1, false}}}},
        {.kind = LITRYN_EDITOR_STYLE_PARAGRAPH,
         .paragraph_field = LITRYN_PUBLISHING_LEADING,
         .paragraph_length = {.absolute = {1, 4, false}, .em = {0, 1, false}}},
        {.kind = LITRYN_EDITOR_STYLE_COMPOSITION,
         .composition_field = LITRYN_COMPOSITION_COMPOSER,
         .composition_amount = 1},
        {.kind = LITRYN_EDITOR_STYLE_COMPOSITION,
         .composition_field = LITRYN_COMPOSITION_HYPHENATION,
         .composition_amount = 0}};
    static const char *const after[4] = {
        "\\style(body, font-size: ", "\\style(body, leading: 18pt, font-size: ",
        "\\style(body, composer: line, leading: ",
        "\\style(body, hyphenate: false, composer: line,"};
    for (unsigned i = 0; i < 4; ++i)
    {
        c[i].sequence = i + 1;
        c[i].revision = i + 1;
        if (c[i].kind != LITRYN_EDITOR_STYLE_PARAGRAPH)
        {
            c[i].style = "body";
        }
        else
        {
            c[i].text = "body";
            c[i].length = 4;
        }
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c[i], &receipt) == LITRYN_OK);
        if (receipt.status != LITRYN_OK || !receipt.update.committed)
            fprintf(stderr, "flat style writer %u: status %d\n", i, (int)receipt.status);
        CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
        if (!session_holds(session, after[i]))
        {
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
            fprintf(stderr, "flat style writer %u: %.*s\n", i, (int)length, (const char *)bytes);
        }
        CHECK(session_holds(session, after[i]));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
        if (report.status != LITRYN_OK)
            fprintf(stderr, "flat style writer %u: %.*s\n", i,
                    (int)report.document.runtime.diagnostic_length, report.document.diagnostic);
        CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    }
    for (unsigned i = 0; i < 4; ++i)
    {
        litryn_editor_command undo = {
            .sequence = 5 + i, .revision = 5 + i, .kind = LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
    }
    CHECK(bytes_are(session, source));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS every style writer edits a flat style, composes and undoes exactly");
    return true;
}

/* The document's style is `\document`'s own options (LANGUAGE §6), and Edit Style writes it as any
 * style: in its option list, or with none written, as `\document`'s list, or as a new
 * `\document(…)` first. A reset of an option nothing writes changes nothing; each change
 * composes, a cold session over its bytes agrees, and Undo returns the exact bytes. */
static bool document_style_writers(void)
{
    static const char *const sources[3] = {
        "\\document(size: a5)\n\\paginate(s){A paragraph of text.}\n",
        "\\document\n\\paginate(s){A paragraph of text.}\n",
        "\\paginate(s){A paragraph of text.}\n"};
    static const char *const after[3][4] = {
        {"\\document(font-size: 12pt, size: a5)", "\\document(leading: 18pt, font-size: 12pt,",
         "\\document(composer: line, leading: 18pt,",
         "\\document(hyphenate: false, composer: line,"},
        {"\\document(font-size: 12pt)\n", "\\document(leading: 18pt, font-size: 12pt)",
         "\\document(composer: line, leading: 18pt,",
         "\\document(hyphenate: false, composer: line,"},
        {"\\document(font-size: 12pt)\n\n\\paginate", "\\document(leading: 18pt, font-size: 12pt)",
         "\\document(composer: line, leading: 18pt,",
         "\\document(hyphenate: false, composer: line,"}};
    for (unsigned k = 0; k < 3; ++k)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1939, &policy,
                                                      sources[k], strlen(sources[k]), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        /* Edit Style reads it before anything writes it: the document's defaults. */
        litryn_editor_composition_state read;
        CHECK(litryn_editor_session_style_settings(
                  session, report.revision, LITRYN_PUBLISHING_DOCUMENT_STYLE, &read) == LITRYN_OK);
        /* Nothing to reset yet: no change, and no Undo step. */
        litryn_editor_command reset = {
            .sequence = 1,
            .revision = 1,
            .kind = LITRYN_EDITOR_STYLE_PROPERTY,
            .property = {.field = LITRYN_PRESENTATION_SIZE, .inherit = true}};
        reset.style = LITRYN_PUBLISHING_DOCUMENT_STYLE;
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &reset, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && !receipt.update.committed);
        CHECK(bytes_are(session, sources[k]));
        litryn_editor_command c[4] = {
            {.kind = LITRYN_EDITOR_STYLE_PROPERTY,
             .property = {.field = LITRYN_PRESENTATION_SIZE,
                          .size = {.absolute = {1, 6, false}, .em = {0, 1, false}}}},
            {.kind = LITRYN_EDITOR_STYLE_PARAGRAPH,
             .paragraph_field = LITRYN_PUBLISHING_LEADING,
             .paragraph_length = {.absolute = {1, 4, false}, .em = {0, 1, false}}},
            {.kind = LITRYN_EDITOR_STYLE_COMPOSITION,
             .composition_field = LITRYN_COMPOSITION_COMPOSER,
             .composition_amount = 1},
            {.kind = LITRYN_EDITOR_STYLE_COMPOSITION,
             .composition_field = LITRYN_COMPOSITION_HYPHENATION,
             .composition_amount = 0}};
        for (unsigned i = 0; i < 4; ++i)
        {
            c[i].sequence = i + 2;
            c[i].revision = i + 1;
            if (c[i].kind != LITRYN_EDITOR_STYLE_PARAGRAPH)
            {
                c[i].style = LITRYN_PUBLISHING_DOCUMENT_STYLE;
            }
            else
            {
                c[i].text = LITRYN_PUBLISHING_DOCUMENT_STYLE;
                c[i].length = sizeof(LITRYN_PUBLISHING_DOCUMENT_STYLE) - 1;
            }
            CHECK(litryn_editor_session_execute(session, &c[i], &receipt) == LITRYN_OK);
            if (receipt.status != LITRYN_OK || !receipt.update.committed)
                fprintf(stderr, "document style writer %u.%u: status %d\n", k, i,
                        (int)receipt.status);
            CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
            if (!session_holds(session, after[k][i]))
            {
                size_t length = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                fprintf(stderr, "document style writer %u.%u: %.*s\n", k, i, (int)length,
                        (const char *)bytes);
            }
            CHECK(session_holds(session, after[k][i]));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
            CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(equals_cold(session, &report));
            const litryn_result settings = litryn_editor_session_style_settings(
                session, report.revision, LITRYN_PUBLISHING_DOCUMENT_STYLE, &read);
            if (settings != LITRYN_OK)
                fprintf(stderr, "document style settings %u.%u: %d\n", k, i, (int)settings);
            CHECK(settings == LITRYN_OK && read.style);
        }
        for (unsigned i = 0; i < 4; ++i)
        {
            litryn_editor_command undo = {
                .sequence = 6 + i, .revision = 5 + i, .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        CHECK(bytes_are(session, sources[k]));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS the document's style is written in \\document as any style, from none or a bare "
         "one, and undoes exactly");
    return true;
}

/* The caret stops' x at logical positions 0 to count of the published text. */
static bool stop_xs(litryn_editor_session *session, size_t count, litryn_i64 *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    for (size_t at = 0; at <= count; ++at)
    {
        bool found = false;
        for (size_t i = 0; i < geometry.count * 2 && !found; ++i)
        {
            litryn_native_edit_stop stop;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                    LITRYN_OK &&
                stop.logical == at)
            {
                out[at] = stop.x;
                found = true;
            }
        }
        CHECK(found);
    }
    return true;
}

/* Opening a document sizes its paginate's pages, then composes the publication, replaying with
 * plans reused the plans sizing searched (each story's two stores are partners). The opening's
 * usage reports that search: the same work a composition with no plan reuse reports for one of its
 * two passes, certified fitting included, beside the result it made. An edit composes once at the
 * last page counts and reports the search of what it composed again. */
static bool opening_reports_its_search(void)
{
    static const char source[] =
        "\\style(basic, align: justify, glyph-scaling: (min: 99%, max: 101%), protrusion: true)\n"
        "\\document(style: basic)\n"
        "\\paginate(text, width: 4in, height: 5in, margin: 0.5in){Typography begins with the "
        "rhythm of ordinary prose. The same words can form an uneven edge or a carefully "
        "justified column, and the reader feels the difference before naming it.\n\n"
        "Narrow measures make the differences easy to inspect. A line may remain underfull when "
        "its spaces cannot absorb the available width, and optical margins let punctuation hang "
        "a little past the edge.}\n";
    const litryn_live_native_policy saved = session_native;
    litryn_live_report opened[2];
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        test_allocator_state memory = {0};
        session_native = saved;
        session_native.reuse_plans = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2161 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report *report = &opened[reuse];
        CHECK(litryn_editor_session_prepare(s, report) == LITRYN_OK &&
              report->phase == LITRYN_LIVE_READY && report->status == LITRYN_OK);
        CHECK(report->flow_passes == 1 && report->optimized && report->optical_edges);
        CHECK(report->search_details[2] && report->search_details[3] && report->optimizer_edges);
        /* An edit's own search, reported as such. */
        const size_t at = (size_t)(strstr(source, "Narrow") - source);
        const litryn_editor_source_change change = {at, at, "Z", 1};
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                   .changes = &change,
                                   .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        litryn_live_report edited;
        CHECK(litryn_editor_session_prepare(s, &edited) == LITRYN_OK &&
              edited.phase == LITRYN_LIVE_READY && edited.status == LITRYN_OK);
        CHECK(edited.search_details[3] && edited.optimizer_edges);
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    session_native = saved;
    /* Without reuse, both passes search; with it, the final pass replays sizing's plans. */
    const litryn_live_report *off = &opened[0], *on = &opened[1];
    CHECK(on->selected_lines == off->selected_lines && on->optical_edges == off->optical_edges &&
          on->adjusted_spaces == off->adjusted_spaces);
    for (size_t i = 2; i < 4; ++i)
    {
        CHECK(2 * on->search_details[i] == off->search_details[i]);
    }
    CHECK(2 * on->optimizer_certified == off->optimizer_certified);
    printf("PASS an opening reports the search its replayed plans came from: %zu certified "
           "fitting queries of %zu, %zu edges\n",
           on->search_details[3], on->search_details[2], on->optimizer_edges);
    return true;
}

/* `tracking` (LANGUAGE §6) through the style-property writer: each caret stop between tracked
 * letters stands after its letter's spacing, exactly one rounded amount of the text's own size per
 * letter, the line's last letter takes none, and a narrow paragraph's lines break where its tracked
 * width says; Undo restores the source. */
static bool tracking_writer_and_caret(void)
{
    static const char *const sources[] = {
        "\\style(body)\n\\paginate(s){\\block(body){HHHH}}\n",
        "\\style(body)\n\\paginate(s, width: 2.5in, height: 6in, margin: 0.25in){\\block(body){The "
        "pilots read "
        "the channel from the colour of the water before the tide turns, and the harbour master "
        "writes down what they saw.}}\n",
        /* Justified and hyphenated: lines that start or end at a reshaped break are composed
         * exactly, the others through the index. */
        "\\style(body)\n\\style(basic, align: justify, hyphenate: true)\n\\document(style: basic)\n"
        "\\paginate(s, width: 2in, height: 6in, margin: 0.25in){\\block(body){Extraordinarily "
        "unmanageable circumstances notwithstanding, the harbourmaster's administrative "
        "responsibilities encompassed navigational documentation, meteorological observations and "
        "hydrographical measurements.}}\n"};
    litryn_i64 before[5], after[5];
    size_t lines[2] = {0};
    for (unsigned k = 0; k < 3; ++k)
    {
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        native.reuse_plans = true;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1941 + k,
                                                      &policy, sources[k], strlen(sources[k]), NULL,
                                                      0, NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        lines[0] = report.selected_lines;
        if (!k)
        {
            CHECK(stop_xs(session, 4, before));
        }
        litryn_editor_command c = {
            .sequence = 1,
            .revision = 1,
            .kind = LITRYN_EDITOR_STYLE_PROPERTY,
            .property = {.field = LITRYN_PRESENTATION_TRACKING,
                         .text = (const unsigned char *)(k ? "0.1em" : "0.25em"),
                         .length = k ? 5 : 6}};
        c.style = "body";
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(session_holds(session, k ? "\\style(body, tracking: 0.1em)"
                                       : "\\style(body, tracking: 0.25em)"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
        if (report.status != LITRYN_OK)
            fprintf(stderr, "tracking %u: status %d %.*s\n", k, (int)report.status,
                    (int)report.document.runtime.diagnostic_length, report.document.diagnostic);
        CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        lines[1] = report.selected_lines;
        if (!k)
        {
            CHECK(stop_xs(session, 4, after));
            /* 0.25em of 12pt, from the materialized size, rounded once. */
            const litryn_i64 size = (litryn_i64)((UINT64_C(4294967296) + 3) / 6);
            const litryn_i64 amount = (size + 2) / 4;
            CHECK(before[0] == after[0]);
            for (size_t i = 1; i <= 4; ++i)
            {
                const litryn_i64 moved = (after[i] - after[0]) - (before[i] - before[0]);
                if (moved != (litryn_i64)(i < 4 ? i : 3) * amount)
                    fprintf(stderr, "tracking stop %zu moved %lld, amount %lld\n", i,
                            (long long)moved, (long long)amount);
                CHECK(moved == (litryn_i64)(i < 4 ? i : 3) * amount);
            }
        }
        else
        {
            if (k == 1 && lines[1] <= lines[0])
                fprintf(stderr, "tracking lines %zu then %zu\n", lines[0], lines[1]);
            CHECK(k == 2 || (lines[0] > 1 && lines[1] > lines[0]));
            CHECK(k == 1 || report.automatic_breaks > 0);
            /* Kept plans and paragraphs give what a cold compose and the complete search give,
             * also after a Source edit of the amount alone. */
            CHECK(equals_cold(session, &report) && equals_reference(session, &report));
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
            const char *at = strstr((const char *)bytes, "0.1em");
            CHECK(at);
            const size_t from = (size_t)(at - (const char *)bytes);
            const litryn_editor_source_change change = {from, from + 5, "-0.05em", 7};
            litryn_editor_command source_edit = {.sequence = 2,
                                                 .revision =
                                                     litryn_editor_session_state(session).revision,
                                                 .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                                 .changes = &change,
                                                 .count = 1};
            CHECK(litryn_editor_session_execute(session, &source_edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(k == 2 || report.selected_lines <= lines[0]);
            CHECK(equals_cold(session, &report) && equals_reference(session, &report));
            litryn_editor_command back = {.sequence = 3,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &back, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        const litryn_u64 revision = litryn_editor_session_state(session).revision;
        litryn_editor_command undo = {
            .sequence = 9, .revision = revision, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(bytes_are(session, sources[k]));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS tracking: written to a style, carets after each letter's spacing, none after the "
         "last, lines break wider, kept plans equal cold and complete search, hyphenated too, "
         "undone");
    return true;
}

/* The character transforms (LANGUAGE §6) through the style-property writer. A horizontal scale
 * narrows each caret stop's advance (every stop between scaled letters moves in, none out) and a
 * narrow paragraph's lines hold more words; a baseline shift, a vertical scale and a slant move no
 * caret stop. Kept plans and paragraphs equal a cold compose and the complete search, justified
 * with glyph scaling and hyphenated too, also after a Source edit of the value alone; Undo restores
 * the source. A value out of range is refused before any edit. */
static bool transforms_writer_and_caret(void)
{
    static const char *const sources[] = {
        "\\style(body)\n\\paginate(s){\\block(body){HHHH}}\n",
        "\\style(body)\n\\paginate(s, width: 2.5in, height: 6in, margin: 0.25in){\\block(body){The "
        "pilots read the channel from the colour of the water before the tide turns, and the "
        "harbour master writes down what they saw.}}\n",
        "\\style(body)\n\\style(basic, align: justify, hyphenate: true, glyph-scaling: (min: 98%, "
        "max: 102%))\n\\document(style: basic)\n"
        "\\paginate(s, width: 2in, height: 6in, margin: 0.25in){\\block(body){Extraordinarily "
        "unmanageable circumstances notwithstanding, the harbourmaster's administrative "
        "responsibilities encompassed navigational documentation, meteorological observations and "
        "hydrographical measurements.}}\n",
        "\\style(lead,caps:small)\n\\style(body,first-line-style:lead)\n"
        "\\paginate(s, width: 2.5in, height: 6in, margin: 0.25in){\\block(body){The pilots read "
        "the channel from the colour of the water before the tide turns.}}\n"};

    static const struct
    {
        litryn_presentation_property field;
        const char *value, *written, *edited, *style;
    } cases[] = {
        {LITRYN_PRESENTATION_HORIZONTAL_SCALE, "50%", "\\style(body, horizontal-scale: 50%)", NULL,
         NULL},
        {LITRYN_PRESENTATION_BASELINE_SHIFT, "3pt", "\\style(body, baseline-shift: 3pt)", NULL,
         NULL},
        {LITRYN_PRESENTATION_VERTICAL_SCALE, "150%", "\\style(body, vertical-scale: 150%)", NULL,
         NULL},
        {LITRYN_PRESENTATION_SLANT, "-12deg", "\\style(body, slant: -12deg)", NULL, NULL},
        {LITRYN_PRESENTATION_HORIZONTAL_SCALE, "80%", "\\style(body, horizontal-scale: 80%)",
         "120%", NULL},
        {LITRYN_PRESENTATION_HORIZONTAL_SCALE, "90%", "\\style(body, horizontal-scale: 90%)",
         "110%", NULL},
        {LITRYN_PRESENTATION_SLANT, "12deg", "\\style(body, slant: 12deg)", "-6deg", NULL},
        {LITRYN_PRESENTATION_BASELINE_SHIFT, "-0.2em", "\\style(body, baseline-shift: -0.2em)",
         "2pt", NULL},
        /* A first line's style: its own words scaled, the rest of the paragraph not. */
        {LITRYN_PRESENTATION_HORIZONTAL_SCALE, "80%", "horizontal-scale:80%", "120%", "lead"}};

    for (unsigned run = 0; run < 2 * sizeof(cases) / sizeof(*cases); ++run)
    {
        /* Each case with plans and pages kept and verified, then cold each time. */
        const unsigned k = run / 2;
        const bool reuse = !(run % 2);
        const unsigned text = k < 4 ? 0 : k < 5 ? 1 : k < 8 ? 2 : 3;
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        native.reuse_plans = reuse;
        native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1961 + run,
                                                      &policy, sources[text], strlen(sources[text]),
                                                      NULL, 0, NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        const size_t lines = report.selected_lines;
        litryn_i64 before[5], after[5];
        if (!text)
        {
            CHECK(stop_xs(session, 4, before));
        }
        litryn_editor_receipt receipt;
        if (!k)
        {
            /* Out of range, or not the property's kind: refused, nothing written. */
            static const char *const refused[] = {"0%", "1001%", "2pt", "50"};
            for (size_t r = 0; r < sizeof(refused) / sizeof(*refused); ++r)
            {
                litryn_editor_command bad = {
                    .sequence = 1,
                    .revision = 1,
                    .kind = LITRYN_EDITOR_STYLE_PROPERTY,
                    .property = {.field = LITRYN_PRESENTATION_HORIZONTAL_SCALE,
                                 .text = (const unsigned char *)refused[r],
                                 .length = strlen(refused[r])}};
                bad.style = "body";
                receipt = (litryn_editor_receipt){0};
                const litryn_result refusal =
                    litryn_editor_session_execute(session, &bad, &receipt);
                CHECK((refusal != LITRYN_OK || receipt.status != LITRYN_OK) &&
                      !receipt.update.committed);
            }
            CHECK(bytes_are(session, sources[0]));
        }
        litryn_editor_command c = {.sequence = 2,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_STYLE_PROPERTY,
                                   .property = {.field = cases[k].field,
                                                .text = (const unsigned char *)cases[k].value,
                                                .length = strlen(cases[k].value)}};
        const char *const style = cases[k].style ? cases[k].style : "body";
        c.style = style;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(session_holds(session, cases[k].written));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
        if (report.status != LITRYN_OK)
            fprintf(stderr, "transform %u: status %d %.*s\n", k, (int)report.status,
                    (int)report.document.runtime.diagnostic_length, report.document.diagnostic);
        CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        if (!text)
        {
            CHECK(stop_xs(session, 4, after));
            CHECK(before[0] == after[0]);
            for (size_t i = 1; i <= 4; ++i)
            {
                const litryn_i64 was = before[i] - before[0], now = after[i] - after[0];
                /* Half as wide, to a design unit's rounding per letter (under 0.01pt); else
                 * unmoved. */
                const litryn_i64 unit = (litryn_i64)i * 600000;
                CHECK(k ? now == was : now < was && 2 * now >= was - unit && 2 * now <= was + unit);
            }
        }
        if (text == 1)
        {
            if (report.selected_lines >= lines)
                fprintf(stderr, "transform lines %zu then %zu\n", lines, report.selected_lines);
            CHECK(lines > 1 && report.selected_lines < lines);
        }
        if (text == 2)
        {
            CHECK(report.automatic_breaks > 0);
        }
        if (cases[k].edited)
        {
            /* A Source edit of the value alone: kept plans still equal cold. */
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
            const char *at = strstr((const char *)bytes, cases[k].value);
            CHECK(at);
            const size_t from = (size_t)(at - (const char *)bytes);
            const litryn_editor_source_change change = {from, from + strlen(cases[k].value),
                                                        cases[k].edited, strlen(cases[k].edited)};
            litryn_editor_command source_edit = {.sequence = 3,
                                                 .revision =
                                                     litryn_editor_session_state(session).revision,
                                                 .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                                 .changes = &change,
                                                 .count = 1};
            CHECK(litryn_editor_session_execute(session, &source_edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(equals_cold(session, &report) && equals_reference(session, &report));
            litryn_editor_command back = {.sequence = 4,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &back, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        litryn_editor_command undo = {.sequence = 9,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(bytes_are(session, sources[text]));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts(
        "PASS character transforms: written to a style, a horizontal scale narrows caret stops and "
        "lines, the others move none, kept and verified or cold plans equal cold and complete "
        "search, justified with glyph scaling and hyphenated too, refused out of range, undone");
    return true;
}

/* round(v × num / den), nearest with ties to even, for nonnegative v. */
static litryn_i64 nearest_even(litryn_i64 v, litryn_i64 num, litryn_i64 den)
{
    const litryn_i64 q = v * num / den, r = v * num % den;
    return 2 * r > den || (2 * r == den && (q & 1)) ? q + 1 : q;
}

/* One style composition part through the style writer, admitted or refused. */
static bool style_part(litryn_editor_session *session, size_t sequence,
                       litryn_composition_field field, long amount, bool admitted)
{
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_STYLE_COMPOSITION,
                               .composition_field = field,
                               .composition_amount = amount};
    c.style = "body";
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
    if ((receipt.status == LITRYN_OK) != admitted)
        fprintf(stderr, "style part %d %ld: status %d\n", (int)field, amount, (int)receipt.status);
    CHECK((receipt.status == LITRYN_OK) == admitted && receipt.update.committed == admitted);
    return true;
}

/* Desired word and letter spacing (LANGUAGE §6) through the style writer: a desired value past
 * an inherited max is refused before any edit; every caret stop after a word space moves by its
 * desired spacing, one after each letter but the last by the desired letter spacing, in a ragged
 * paragraph; lines break wider; kept plans equal a cold compose and the complete search, justified
 * and hyphenated too, also after a Source edit of the value alone. */
static bool desired_writer_and_caret(void)
{
    static const char *const sources[] = {
        "\\style(body)\n\\paginate(s){\\block(body){H H H H}}\n",
        "\\style(body)\n\\paginate(s){\\block(body){HHHH}}\n",
        "\\style(body)\n\\paginate(s, width: 2.5in, height: 6in, margin: 0.25in){\\block(body){The "
        "pilots read the channel from the colour of the water before the tide turns, and the "
        "harbour master writes down what they saw.}}\n",
        "\\style(body)\n\\style(basic, align: justify, hyphenate: true)\n\\document(style: basic)\n"
        "\\paginate(s, width: 2in, height: 6in, margin: 0.25in){\\block(body){Extraordinarily "
        "unmanageable circumstances notwithstanding, the harbourmaster's administrative "
        "responsibilities encompassed navigational documentation, meteorological observations and "
        "hydrographical measurements.}}\n"};
    litryn_i64 before[8], after[8];
    litryn_i64 space = 0;
    for (unsigned k = 0; k < 4; ++k)
    {
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        native.reuse_plans = true;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1951 + k,
                                                      &policy, sources[k], strlen(sources[k]), NULL,
                                                      0, NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        const size_t lines = report.selected_lines;
        const size_t stops = k == 0 ? 7 : 4;
        if (k < 2)
        {
            CHECK(stop_xs(session, stops, before));
        }
        size_t sequence = 1;
        if (k == 0 || k == 2)
        {
            /* Past the inherited 133% max: refused, nothing written. */
            CHECK(style_part(session, sequence++, LITRYN_COMPOSITION_WORD_SPACING_DESIRED, 150,
                             false));
            CHECK(bytes_are(session, sources[k]));
            CHECK(style_part(session, sequence++, LITRYN_COMPOSITION_WORD_SPACING_MAX, 200, true));
            CHECK(style_part(session, sequence++, LITRYN_COMPOSITION_WORD_SPACING_DESIRED,
                             k ? 200 : 150, true));
            CHECK(session_holds(session, k ? "word-spacing: (desired: 200%, max: 200%)"
                                           : "word-spacing: (desired: 150%, max: 200%)"));
        }
        else if (k == 1)
        {
            CHECK(style_part(session, sequence++, LITRYN_COMPOSITION_LETTER_SPACING_DESIRED, 200,
                             false));
            CHECK(
                style_part(session, sequence++, LITRYN_COMPOSITION_LETTER_SPACING_MAX, 300, true));
            CHECK(style_part(session, sequence++, LITRYN_COMPOSITION_LETTER_SPACING_DESIRED, 200,
                             true));
        }
        else
        {
            CHECK(
                style_part(session, sequence++, LITRYN_COMPOSITION_WORD_SPACING_DESIRED, 90, true));
            CHECK(
                style_part(session, sequence++, LITRYN_COMPOSITION_LETTER_SPACING_MIN, -100, true));
            CHECK(style_part(session, sequence++, LITRYN_COMPOSITION_LETTER_SPACING_DESIRED, -50,
                             true));
        }
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
        if (report.status != LITRYN_OK)
            fprintf(stderr, "desired %u: status %d %.*s\n", k, (int)report.status,
                    (int)report.document.runtime.diagnostic_length, report.document.diagnostic);
        CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        if (k == 0)
        {
            /* Tinos's 0.25em space at 12pt from the materialized size, half again, each rounded
             * once. */
            CHECK(stop_xs(session, stops, after));
            space = nearest_even(nearest_even(INT64_C(4294967296), 1, 6), 512, 2048);
            CHECK(before[2] - before[1] >= space - 1 && before[2] - before[1] <= space + 1);
            const litryn_i64 delta = nearest_even(space, 50, 100);
            for (size_t i = 0; i <= stops; ++i)
            {
                const litryn_i64 moved = (after[i] - after[0]) - (before[i] - before[0]);
                const litryn_i64 spaces = (litryn_i64)(i / 2);
                if (moved != spaces * delta)
                    fprintf(stderr, "desired word stop %zu moved %lld, delta %lld\n", i,
                            (long long)moved, (long long)delta);
                CHECK(moved == spaces * delta);
            }
        }
        else if (k == 1)
        {
            /* 2% of the face's space, the same space as above, rounded once; none after the last
             * letter. */
            CHECK(stop_xs(session, stops, after) && space > 0);
            const litryn_i64 letter = nearest_even(space, 200, 10000);
            for (size_t i = 0; i <= stops; ++i)
            {
                const litryn_i64 moved = (after[i] - after[0]) - (before[i] - before[0]);
                const litryn_i64 pairs = (litryn_i64)(i < stops ? i : stops - 1);
                if (moved != pairs * letter)
                    fprintf(stderr, "desired letter stop %zu moved %lld, letter %lld\n", i,
                            (long long)moved, (long long)letter);
                CHECK(moved == pairs * letter);
            }
        }
        else
        {
            if (k == 2 && report.selected_lines <= lines)
                fprintf(stderr, "desired lines %zu then %zu\n", lines, report.selected_lines);
            CHECK(k == 3 || report.selected_lines > lines);
            CHECK(k == 2 || report.automatic_breaks > 0);
            CHECK(equals_cold(session, &report) && equals_reference(session, &report));
            /* A Source edit of the value alone. */
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
            const char *at = strstr((const char *)bytes, k == 2 ? "desired: 200%" : "desired: 90%");
            CHECK(at);
            const size_t from = (size_t)(at - (const char *)bytes) + 9;
            const litryn_editor_source_change change = {from, from + (k == 2 ? 4 : 3),
                                                        k == 2 ? "110%" : "95%", k == 2 ? 4 : 3};
            litryn_editor_command source_edit = {.sequence = sequence++,
                                                 .revision =
                                                     litryn_editor_session_state(session).revision,
                                                 .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                                 .changes = &change,
                                                 .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &source_edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS desired spacing: written to a style, refused past an inherited bound, carets after "
         "each space's and letter's desired spacing, lines break wider, kept plans equal cold and "
         "complete search, justified and hyphenated too");
    return true;
}

/* Each document composition setting writes a value the document then composes with: the planner's
 * spellings pass typography, not only the parser (hyphenate once wrote `off`). */
static bool composition_settings_compose(void)
{
    static const struct
    {
        litryn_composition_field field;
        long value;
    } cases[] = {{LITRYN_COMPOSITION_ALIGNMENT, 0},
                 {LITRYN_COMPOSITION_ALIGNMENT, 1},
                 {LITRYN_COMPOSITION_ALIGNMENT, 2},
                 {LITRYN_COMPOSITION_ALIGNMENT, 3},
                 {LITRYN_COMPOSITION_HYPHENATION, 0},
                 {LITRYN_COMPOSITION_HYPHENATION, 1},
                 {LITRYN_COMPOSITION_WORD_SPACING_MIN, 50},
                 {LITRYN_COMPOSITION_WORD_SPACING_DESIRED, 90},
                 {LITRYN_COMPOSITION_WORD_SPACING_DESIRED, 133},
                 {LITRYN_COMPOSITION_WORD_SPACING_MAX, 200},
                 {LITRYN_COMPOSITION_LETTER_SPACING_DESIRED, 0},
                 {LITRYN_COMPOSITION_GLYPH_SCALING_MIN, 980000},
                 {LITRYN_COMPOSITION_GLYPH_SCALING_MAX, 1000001},
                 {LITRYN_COMPOSITION_LETTER_SPACING_MIN, -500},
                 {LITRYN_COMPOSITION_LETTER_SPACING_MAX, 5},
                 {LITRYN_COMPOSITION_PROTRUSION, 0},
                 {LITRYN_COMPOSITION_PROTRUSION, 1},
                 {LITRYN_COMPOSITION_LINE_PENALTY, 1000000}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        static const char source[] = "\\style(basic, language:\"en-us\", align:justify)\n"
                                     "\\document(style: basic)\n"
                                     "\\paginate(s){A paragraph.}\n";
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1937, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_SET_COMPOSITION,
                                   .composition_field = cases[i].field,
                                   .composition_amount = cases[i].value};
        litryn_editor_receipt receipt;
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
        if (receipt.status != LITRYN_OK)
            fprintf(stderr, "composition field %d value %ld: receipt %d\n", (int)cases[i].field,
                    cases[i].value, (int)receipt.status);
        CHECK(receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
        if (report.status != LITRYN_OK)
            fprintf(stderr, "composition field %d value %ld: %.*s\n", (int)cases[i].field,
                    cases[i].value, (int)report.document.runtime.diagnostic_length,
                    report.document.diagnostic);
        CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }

    /* A desired value past the min or max the document has, or desired glyph scaling other than
     * 100%, is refused before any edit. */
    static const struct
    {
        litryn_composition_field field;
        long value;
    } refused[] = {{LITRYN_COMPOSITION_WORD_SPACING_DESIRED, 134},
                   {LITRYN_COMPOSITION_WORD_SPACING_DESIRED, 79},
                   {LITRYN_COMPOSITION_WORD_SPACING_MAX, 99},
                   {LITRYN_COMPOSITION_LETTER_SPACING_DESIRED, 10},
                   {LITRYN_COMPOSITION_GLYPH_SCALING_DESIRED, 990000}};

    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        static const char source[] = "\\style(basic, align:justify)\n\\document(style: basic)\n"
                                     "\\paginate(s){A paragraph.}\n";
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1937, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_SET_COMPOSITION,
                                   .composition_field = refused[i].field,
                                   .composition_amount = refused[i].value};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status != LITRYN_OK && !receipt.update.committed);
        CHECK(bytes_are(session, source));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS every document composition setting composes");
    return true;
}

/* New Style from Preset's starting sets (apps/editor/src/edits/typography_units.ts) as the typed
 * values they write: 0 Book body, 1 Narrow column, 2 Display heading. The style holds only the
 * values that change what it would have without them, its document's style and the engine's
 * defaults below it, and composes: its generated properties pass typography, not only the parser
 * (a generated `font-weight` once spelled a Boolean). */
static litryn_quantity_length points(litryn_u64 n)
{
    litryn_u64 a = n, b = 72;
    while (b)
    {
        const litryn_u64 t = a % b;
        a = b;
        b = t;
    }
    return n ? (litryn_quantity_length){.absolute = {n / a, 72 / a, false}, .em = {0, 1, false}}
             : (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
}

static bool style_preset_at(int line, const char *source, unsigned recipe, const char *expected)
{
#define STYLE_CAPS "ABCDEFGH-ABCDEFGH-ABCDEFGH-ABCDEFGH-ABCDEFGH-ABCDEFGH-ABCDEFGH-ABCDEFGH-"
    static const char long_tag[] =
        "DA-X-" STYLE_CAPS STYLE_CAPS STYLE_CAPS STYLE_CAPS STYLE_CAPS STYLE_CAPS "Z";
#undef STYLE_CAPS
    /* 0 body text, 1 narrow, 2 display, 3 body text in a long language tag. */
    const bool display = recipe == 2, narrow = recipe == 1, long_language = recipe == 3;
    const litryn_publishing_style_values values = {
        .written = (1u << LITRYN_PUBLISHING_STYLE_VALUE_COUNT) - 1,
        .size = points(display  ? 24
                       : narrow ? 10
                                : 11),
        .leading = points(display  ? 28
                          : narrow ? 13
                                   : 14),
        .space_before = points(0),
        .space_after = points(display ? 12 : 6),
        .weight = display ? 700 : 400,
        .keep_with_next = display ? 1 : 0,
        .orphans = display ? 0 : 2,
        .widows = display ? 0 : 2,
        .language = (const unsigned char *)(long_language ? long_tag : "en-us"),
        .language_length = long_language ? sizeof(long_tag) - 1 : 5};
    const litryn_composition_field fields[] = {
        LITRYN_COMPOSITION_ALIGNMENT,          LITRYN_COMPOSITION_HYPHENATION,
        LITRYN_COMPOSITION_WORD_SPACING_MIN,   LITRYN_COMPOSITION_WORD_SPACING_MAX,
        LITRYN_COMPOSITION_GLYPH_SCALING_MIN,  LITRYN_COMPOSITION_GLYPH_SCALING_MAX,
        LITRYN_COMPOSITION_LETTER_SPACING_MIN, LITRYN_COMPOSITION_LETTER_SPACING_MAX,
        LITRYN_COMPOSITION_PROTRUSION,         LITRYN_COMPOSITION_LINE_PENALTY,
        LITRYN_COMPOSITION_AUTOMATIC_PENALTY};
    const long amounts[] = {display ? 0 : 1,
                            !display,
                            75,
                            narrow ? 175 : 150,
                            display ? 1000000 : 990000,
                            display ? 1000000 : 1010000,
                            0,
                            0,
                            !display,
                            10,
                            display ? 0 : 100};
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1936, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    /* What the document's style resolves to, read before the style exists. */
    litryn_editor_composition_state document;
    CHECK(litryn_editor_session_style_settings(session, 1, LITRYN_PUBLISHING_DOCUMENT_STYLE,
                                               &document) == LITRYN_OK);
    litryn_editor_command c = {.sequence = 1,
                               .revision = 1,
                               .kind = LITRYN_EDITOR_STYLE_CREATE,
                               .compact_source = true,
                               .style_values = &values,
                               .composition_fields = fields,
                               .composition_values = amounts,
                               .composition_count = sizeof(fields) / sizeof(*fields)};
    c.style = "BookBody";
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
    const size_t want = strlen(expected);
    bool found = false;
    for (size_t at = 0; !found && at + want <= length; ++at)
        found = !memcmp(bytes + at, expected, want);
    if (!found)
        fprintf(stderr, "style line %d: %.*s\n", line, (int)length, (const char *)bytes);
    CHECK(found);
    /* Each composition field the style writes differs from the document's, as the resolver
     * reads both. */
    litryn_editor_composition_state own;
    CHECK(litryn_editor_session_style_settings(session, 2, "BookBody", &own) == LITRYN_OK);
    for (unsigned field = 0; field < LITRYN_COMPOSITION_FIELD_COUNT; ++field)
    {
        const bool record =
            field == LITRYN_COMPOSITION_WORD_SPACING || field == LITRYN_COMPOSITION_GLYPH_SCALING ||
            field == LITRYN_COMPOSITION_LETTER_SPACING || field == LITRYN_COMPOSITION_SCORING;
        if (!record && (own.specified & (1u << field)) &&
            litryn_composition_value(&own.spec, field) ==
                litryn_composition_value(&document.spec, field))
        {
            fprintf(stderr, "style line %d: field %u restates the document's\n", line, field);
            CHECK(false);
        }
    }
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
    if (report.status != LITRYN_OK)
        fprintf(stderr, "style line %d: status %d outcome %d: %.*s\n", line, (int)report.status,
                (int)report.document.outcome, (int)report.document.runtime.diagnostic_length,
                report.document.diagnostic);
    CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    return true;
}

#define style_preset(...) style_preset_at(__LINE__, __VA_ARGS__)

static bool duplicate_named_style(void)
{
#define PREFIX "\xef\xbb\xbf\\let(aside-2: 12pt)\r\n\\style(aside-3, italic: true)\r\n"
#define DETAILS " , -- preserve the expression\r\n font-size: aside-2, italic:true)"
#define ORIGINAL \
    "\\style( aside" DETAILS " -- original\r\n\\style(automatic, for: \\heading, italic:true)\r\n" \
    "\\paginate(s){\\block(aside){Body.}}\r\n"
    static const char source[] = PREFIX ORIGINAL;
    static const char expected[] = PREFIX "\\style( aside-4" DETAILS "\r\n" ORIGINAL;
#undef ORIGINAL
#undef DETAILS
#undef PREFIX
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1937, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_editor_command c = {
        .sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_STYLE_DUPLICATE, .style = "aside"};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(bytes_are(session, expected) && litryn_editor_session_history(session).steps == 1);
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK && receipt.replayed);
    c.style = "aside-3";
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(bytes_are(session, expected));
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    c = (litryn_editor_command){.sequence = 2, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed && bytes_are(session, source));
    const char *const refused[] = {"automatic", "#document", "missing", "aside-4"};
    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        c = (litryn_editor_command){.sequence = 3 + i,
                                    .revision = 3,
                                    .kind = LITRYN_EDITOR_STYLE_DUPLICATE,
                                    .style = refused[i]};
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status != LITRYN_OK && !receipt.update.committed &&
              bytes_are(session, source));
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    return true;
}

static bool style_create_composes(void)
{
    static const char plain[] = "\\paginate(s){\\block(BookBody){A paragraph.}}\n";
    /* A tag of 438 bytes, written in capitals, is written as a short one is, normalized. */
#define STYLE_EIGHT "abcdefgh-abcdefgh-abcdefgh-abcdefgh-abcdefgh-abcdefgh-abcdefgh-abcdefgh-"
    CHECK(style_preset(plain, 3,
                       "\\style(BookBody,font-size:11pt,language:\"da-x-" STYLE_EIGHT STYLE_EIGHT
                           STYLE_EIGHT STYLE_EIGHT STYLE_EIGHT STYLE_EIGHT "z\",leading:14pt,"));
#undef STYLE_EIGHT
    /* Over the engine's defaults: the language, weight, upright, break, keep, alignment,
     * hyphenation, unscaled glyphs, unspaced letters, line penalty and protrusion they restate
     * are left out, and layout's 6pt after and 1.2em leading (litryn_publishing_paragraph_default):
     * none of the presets leads at 1.2em. Space before is a heading's 12pt, so it is written.
     * The hyphen penalty is read as the style resolves it once justified, settled as the composer
     * reads it: Book body's and Narrow column's are left out where they equal justified text's. */
    char book[320];
    litryn_composition_spec justified = litryn_composition_defaults();
    CHECK(litryn_composition_set(&justified, LITRYN_COMPOSITION_ALIGNMENT, 1) ==
          LITRYN_DOCUMENT_CONFIG_RESOLVED);
    const unsigned penalty = justified.scoring[1];
    snprintf(book, sizeof(book),
             "\\style(BookBody,font-size:11pt,leading:14pt,space-before:0pt,orphans:2,widows:2,"
             "align:justify,word-spacing:(min:75%%,max:150%%),glyph-scaling:"
             "(min:99%%,max:101%%),protrusion:true%s)",
             penalty == 100 ? "" : ",scoring:(auto-hyphen-penalty:100)");
    CHECK(style_preset(plain, 0, book));
    /* A penalty the document writes is what the style would have, whatever its alignment. */
    CHECK(style_preset("\\document(scoring: (auto-hyphen-penalty: 5))\n"
                       "\\paginate(s){\\block(BookBody){A paragraph.}}\n",
                       0, "protrusion:true,scoring:(auto-hyphen-penalty:100))"));
    char narrow[320];
    snprintf(narrow, sizeof(narrow),
             "\\style(BookBody,font-size:10pt,leading:13pt,space-before:0pt,orphans:2,"
             "widows:2,align:justify,word-spacing:(min:75%%,max:175%%),glyph-scaling:"
             "(min:99%%,max:101%%),protrusion:true%s)",
             penalty == 100 ? "" : ",scoring:(auto-hyphen-penalty:100)");
    CHECK(style_preset(plain, 1, narrow));
    CHECK(style_preset(plain, 2,
                       "\\style(BookBody,font-size:24pt,font-weight:700,leading:28pt,space-before:"
                       "0pt,space-after:12pt,keep-with-next:1,hyphenate:false,word-spacing:(min:"
                       "75%,max:150%),scoring:(auto-hyphen-penalty:0))"));
    /* The document's own values are what the style would have: hyphenation off there makes
     * hyphenation on a change, and a size, language, orphans and protrusion it sets are not. */
    CHECK(style_preset("\\document(hyphenate: false, font-size: 11pt, language: \"en-US\", "
                       "orphans: 2, protrusion: true)\n"
                       "\\paginate(s){\\block(BookBody){A paragraph.}}\n",
                       0,
                       "\\style(BookBody,leading:14pt,space-before:0pt,widows:2,"
                       "align:justify,hyphenate:true,word-spacing:(min:75%,max:150%),glyph-"
                       "scaling:(min:99%,max:101%))"));
    /* Through the style `\document` names: its bold italic makes the engine's upright 400 a
     * change, and its 2em is 24pt over the 12pt baseline, so a 24pt size is not. */
    CHECK(style_preset(
        "\\style(house, font-weight: 700, italic: true, font-size: 2em, "
        "leading: 28pt)\n"
        "\\document(style: house)\n"
        "\\paginate(s){\\block(BookBody){A paragraph.}}\n",
        0, "\\style(BookBody,font-size:11pt,font-weight:400,italic:false,leading:14pt,"));
    CHECK(style_preset("\\style(house, font-weight: 700, italic: true, font-size: 2em, "
                       "leading: 28pt)\n"
                       "\\document(style: house)\n"
                       "\\paginate(s){\\block(BookBody){A paragraph.}}\n",
                       2,
                       "\\style(BookBody,italic:false,space-before:0pt,space-after:12pt,"
                       "keep-with-next:1,"));
    /* A spacing the document writes in em is the new style's at its own size: 0.5em of the
     * display's 24pt is its 12pt after, left out, and layout's 6pt after is no longer what the
     * body would have. */
    CHECK(style_preset("\\document(space-after: 0.5em)\n"
                       "\\paginate(s){\\block(BookBody){A paragraph.}}\n",
                       2,
                       "\\style(BookBody,font-size:24pt,font-weight:700,leading:28pt,space-before:"
                       "0pt,keep-with-next:1,"));
    CHECK(style_preset("\\document(space-after: 0.5em)\n"
                       "\\paginate(s){\\block(BookBody){A paragraph.}}\n",
                       0, "space-before:0pt,space-after:6pt,orphans:2,"));
    puts("PASS every new-style shortcut composes and writes only what changes");
    return true;
}

/* \underline, \color and \nobreak bodies are typed into like any format body. */
static bool short_format_typing(void)
{
    static const char source[] =
        "\\paginate(s){\\underline{ab} \\color((r: 160, g: 40, b: 20)){cd} \\nobreak{e f}}\n";
    static const char *const typed[] = {
        "\\paginate(s){\\underline{aXb} \\color((r: 160, g: 40, b: 20)){cd} \\nobreak{e f}}\n",
        "\\paginate(s){\\underline{aXb} \\color((r: 160, g: 40, b: 20)){cXd} \\nobreak{e f}}\n",
        "\\paginate(s){\\underline{aXb} \\color((r: 160, g: 40, b: 20)){cXd} \\nobreak{e Xf}}\n"};
    /* Published text "ab cd e f": inside the underline before b, the colour before d, and the
     * kept-together text before f; each moves later by the X typed before it. */
    static const size_t at[] = {1, 5, 10};
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1935, &policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target caret;
        CHECK(caret_at(session, at[i], &caret));
        litryn_editor_command c = {.sequence = i + 1,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = caret,
                                   .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                   .text = "X",
                                   .length = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(bytes_are(session, typed[i]));
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS text typed into \\underline, \\color and \\nobreak lands in their bodies");
    return true;
}

/* Typing into a transformed \format and deleting what was typed: a leaning, a stretched and a
 * plain span each take the letter and give it back, the bytes exact. */
static bool transformed_span_typing(void)
{
    static const char *const styles[] = {"font-size:11pt", "font-size:11pt", "slant:12deg",
                                         "vertical-scale:135%"};
    bool outcome[4] = {false};
    for (size_t k = 0; k < 4; ++k)
    {
        char source[256], typed[256];
        snprintf(source, sizeof(source),
                 k ? "\\style(lean,%s)\n\\paginate(s){it \\format(lean){in her own hand}.}\n"
                   : "\\style(lean,%s)\n\\paginate(s){it in her own hand.}\n",
                 styles[k]);
        snprintf(typed, sizeof(typed),
                 k ? "\\style(lean,%s)\n\\paginate(s){it \\format(lean){in hXer own hand}.}\n"
                   : "\\style(lean,%s)\n\\paginate(s){it in hXer own hand.}\n",
                 styles[k]);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1990 + k,
                                                      &policy, source, strlen(source), NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        /* Published "it in her own hand.": before the e of her. */
        litryn_live_edit_target caret;
        CHECK(caret_at(session, 7, &caret));
        litryn_editor_command c = {.sequence = 1,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = caret,
                                   .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                   .text = "X",
                                   .length = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(bytes_are(session, typed));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        /* Backspace as the hosts send it (delete_adjacent): the range from the caret back to
         * its adjacent stop, emptied. */
        litryn_live_edit_target back;
        CHECK(stop_target(session, 8, false, &back));
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        litryn_native_edit_hit hit;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
              litryn_native_edit_adjacent(snap.interaction, geometry.identity, back.anchor, false,
                                          &hit) == LITRYN_OK);
        CHECK(hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.logical == 7);
        back.focus = hit.stop.id;
        litryn_editor_command d = {.sequence = 2,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = back,
                                   .action = LITRYN_LIVE_EDIT_REPLACE_RANGE};
        CHECK(litryn_editor_session_execute(session, &d, &receipt) == LITRYN_OK);
        /* A named style's span takes it back as plain text does, whatever the style sets, and a
         * transform changes neither. */
        outcome[k] = receipt.status == LITRYN_OK && receipt.update.committed;
        CHECK(bytes_are(session, outcome[k] ? source : typed));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    CHECK(outcome[0] && outcome[1] && outcome[2] && outcome[3]);
    puts("PASS typing into a leaning or stretched span, and Backspace there, as in a plain span");
    return true;
}

/* Capitals (LANGUAGE §6) in the session's Tinos, which has no small capitals: `caps` written
 * through the style writer, small capitals synthesized and `caps: all` set as capitals, then a
 * letter typed among them; kept and verified plans, or none, equal cold and the complete search. */
static bool capitals_writer_and_typing(void)
{
    static const char source[] =
        "\\style(body)\n\\paginate(s, width: 2.5in, height: 6in, margin: 0.25in){\\block(body){The "
        "pilots read the channel from the colour of the water before the tide turns.}}\n";
    static const char *const values[] = {"small", "all", "all-small"};
    for (unsigned run = 0; run < 6; ++run)
    {
        const bool reuse = !(run % 2);
        const char *const value = values[run / 2];
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        native.reuse_plans = reuse;
        native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2061 + run,
                                                      &policy, source, strlen(source), NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_STYLE_PROPERTY,
                                   .property = {.field = LITRYN_PRESENTATION_CAPS,
                                                .text = (const unsigned char *)value,
                                                .length = strlen(value)}};
        c.style = "body";
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        char written[64];
        snprintf(written, sizeof(written), "\\style(body, caps: %s)", value);
        CHECK(session_holds(session, written));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        /* "The pilots": a lowercase letter typed after its p, and a capital after it. */
        static const char *const typed[] = {"x", "Q"};
        for (size_t t = 0; t < 2; ++t)
        {
            litryn_live_edit_target caret;
            CHECK(caret_at(session, 5 + t, &caret));
            litryn_editor_command e = {.sequence = 2 + t,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                       .text = typed[t],
                                       .length = 1};
            CHECK(litryn_editor_session_execute(session, &e, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        }
        CHECK(session_holds(session, "The pxQilots"));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS capitals: caps written through the style writer, small capitals synthesized for "
         "Tinos and caps: all, typing among them, kept and verified plans or none equal cold");
    return true;
}

/* `italic: toggle` written through the style writer (LANGUAGE §6): the words inside italic text
 * turn upright, as an \emph there is, equal to cold with kept and verified plans or none; another
 * word is refused. */
static bool italic_toggle_writer(void)
{
    static const char source[] =
        "\\style(body, italic: true)\n\\style(flip)\n\\paginate(s, width: 2.5in, height: 6in, "
        "margin: 0.25in){\\block(body){The pilots \\format(flip){read the channel} from the "
        "colour of the \\emph{water}.}}\n";
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        native.reuse_plans = reuse != 0;
        native.verify_pages = reuse != 0;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2081 + reuse,
                                                      &policy, source, strlen(source), NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_STYLE_PROPERTY,
                                   .property = {.field = LITRYN_PRESENTATION_EMPHASIS,
                                                .text = (const unsigned char *)"toggle",
                                                .length = 6}};
        c.style = "flip";
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(session_holds(session, "\\style(flip, italic: toggle)"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        c.sequence = 2;
        c.revision = litryn_editor_session_state(session).revision;
        c.property.text = (const unsigned char *)"flip";
        c.property.length = 4;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              !receipt.update.committed);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS italic toggle: written through the style writer, equal to cold and the complete "
         "search with kept and verified plans or none; another word refused");
    return true;
}

/* `features` (LANGUAGE §6) in Source Serif: written through the style writer, its tag swapped
 * by a Source edit for another of the same length (`zero` for `case`: the list's range is the same,
 * only its bytes differ, so only signing them tells the plans apart), a letter typed in a narrow
 * hyphenated paragraph of `aalt` alternates (the line reshapers), each equal to a cold session with
 * kept and verified plans or none; an owned tag is refused before any edit. */
static bool features_writer_and_typing(void)
{
    static const char source[] =
        "\\font(\"Serif\", file: \"fonts/serif.ttf\")\n"
        "\\style(body, font-family: \"Serif\", hyphenate: true)\n\\style(slashed)\n"
        "\\paginate(s, width: 1.6in, height: 6in, margin: 0.1in){\\block(body){In 1874 the "
        "\\format(slashed){1040 soundings} were read. \\format(features: [\"aalt\"]){"
        "uncharacteristically} late.}}\n";
    litryn_vector font;
    CHECK(
        read_fixture(LITRYN_TEST_ROOT "/tests/fonts/source-serif/SourceSerif4-Regular.otf", &font));
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        native.reuse_plans = reuse != 0;
        native.verify_pages = reuse != 0;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2091 + reuse,
                                                      &policy, source, strlen(source), NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(session, "fonts/serif.ttf", font.data,
                                                   font.length) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(variable_equals_cold(session, &report, &font));
        litryn_vector plain = {0};
        CHECK(litryn_editor_session_facts(session, report.revision, report.publication,
                                          16 * 1024 * 1024, &plain) == LITRYN_OK);
        litryn_editor_receipt receipt;
        static const char zero[] = "[\"zero\"]";
        litryn_editor_command c = {.sequence = 1,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_STYLE_PROPERTY,
                                   .property = {.field = LITRYN_PRESENTATION_FEATURES,
                                                .text = (const unsigned char *)zero,
                                                .length = strlen(zero)}};
        c.style = "slashed";
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(session_holds(session, "\\style(slashed, features: [\"zero\"])"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(variable_equals_cold(session, &report, &font));
        litryn_vector slashed = {0};
        CHECK(litryn_editor_session_facts(session, report.revision, report.publication,
                                          16 * 1024 * 1024, &slashed) == LITRYN_OK);
        CHECK(slashed.length != plain.length || memcmp(slashed.data, plain.data, plain.length));
        /* `zero` for `case` in Source: the same range, other glyphs. */
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        const char *at = strstr(bytes, "\"zero\"");
        CHECK(at != NULL);
        const size_t start = (size_t)(at - bytes) + 1;
        const litryn_editor_source_change change = {start, start + 4, "case", 4};
        litryn_editor_command e = {.sequence = 2,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                   .changes = &change,
                                   .count = 1};
        CHECK(litryn_editor_session_execute(session, &e, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(variable_equals_cold(session, &report, &font));
        litryn_vector cased = {0};
        CHECK(litryn_editor_session_facts(session, report.revision, report.publication,
                                          16 * 1024 * 1024, &cased) == LITRYN_OK);
        CHECK(cased.length != slashed.length || memcmp(cased.data, slashed.data, cased.length));
        litryn_vector_destroy(&plain);
        litryn_vector_destroy(&slashed);
        litryn_vector_destroy(&cased);
        /* A letter typed in the hyphenated word of alternates, then one at its end. */
        for (size_t k = 0; k < 2; ++k)
        {
            /* Published "In 1874 the 1040 soundings were read. uncharacteristically late.": after
             * "uncharac" (46), then after the word (59, one letter typed before it). */
            litryn_live_edit_target caret;
            CHECK(caret_at(session, k ? 59 : 46, &caret));
            litryn_editor_command te = {.sequence = 3 + k,
                                        .revision = litryn_editor_session_state(session).revision,
                                        .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                        .target = caret,
                                        .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                        .text = "a",
                                        .length = 1};
            CHECK(litryn_editor_session_execute(session, &te, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(variable_equals_cold(session, &report, &font));
        }
        /* The caret after the span's last letter types after the span, as anywhere. */
        CHECK(session_holds(session, "{uncharacateristically}a late"));
        /* A tag another property sets: refused before any edit. */
        c.sequence = 5;
        c.revision = litryn_editor_session_state(session).revision;
        c.property.text = (const unsigned char *)"[\"liga\"]";
        c.property.length = 8;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              !receipt.update.committed);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    litryn_vector_destroy(&font);
    puts("PASS features: written through the style writer, a tag swapped in Source, typing in "
         "hyphenated alternates, each equal to cold with kept and verified plans or none; an owned "
         "tag refused");
    return true;
}

/* `tracking` (LANGUAGE §6) between typographic character units (CSS Text 3 §8): a Devanagari
 * paragraph (Noto Sans Devanagari: conjuncts whose half forms are clusters of their own, which
 * take no spacing) and an Arabic one (Amiri, right to left, joining forms and lam-alef kept),
 * narrow enough to break; the amount written through the style writer, a letter typed inside a
 * word, and the amount changed in Source, each equal to a cold session with kept and verified
 * plans or none. */
static bool tracked_units_editing(void)
{
    static const struct
    {
        const char *font, *text, *typed;
        size_t at;
        const char *style, *amount, *changed; /* Each five bytes. */
    } cases[] = {
        /* क्षमा फ़िल्म विद्यालय, five times: a letter typed after क्ष. */
        {LITRYN_TEST_ROOT "/dependencies/harfbuzz/test/subset/data/fonts/NotoSansDevanagari-"
                          "Regular.ttf",
         "\xe0\xa4\x95\xe0\xa5\x8d\xe0\xa4\xb7\xe0\xa4\xae\xe0\xa4\xbe \xe0\xa4\xab\xe0\xa4\xbc"
         "\xe0\xa4\xbf\xe0\xa4\xb2\xe0\xa5\x8d\xe0\xa4\xae \xe0\xa4\xb5\xe0\xa4\xbf\xe0\xa4\xa6"
         "\xe0\xa5\x8d\xe0\xa4\xaf\xe0\xa4\xbe\xe0\xa4\xb2\xe0\xa4\xaf ",
         "\xe0\xa4\x95", 9, "", "0.6em", "0.3em"},
        /* سلام لله بحر, five times: a letter typed after س. */
        {LITRYN_TEST_ROOT "/dependencies/harfbuzz/test/subset/data/fonts/Amiri-Regular.ttf",
         "\xd8\xb3\xd9\x84\xd8\xa7\xd9\x85 \xd9\x84\xd9\x84\xd9\x87 \xd8\xa8\xd8\xad\xd8\xb1 ",
         "\xd8\xa8", 2, "", "0.6em", "0.3em"},
        /* Tinos, justified and hyphenated, its accents decomposed, three times: a reshaped
         * word's part holds a letter and its mark, one unit (line_discretionary's JOINED). A letter
         * typed after Ex. */
        {LITRYN_TEST_ROOT "/dependencies/fonts/tinos/Tinos-Regular.ttf",
         "Extraordinarily unmanage\xcc\x81"
         "able circumstance\xcc\x81s notwithstanding, the "
         "harbourmaste\xcc\x81r's administrative responsibilitie\xcc\x81s ",
         "e", 2, ", align: justify, hyphenate: true", "0.1em", "0.2em"}};

    for (size_t c = 0; c < 3; ++c)
    {
        litryn_vector font;
        CHECK(read_fixture(cases[c].font, &font));
        char source[2048];
        CHECK(snprintf(source, sizeof(source),
                       "\\font(\"Serif\", file: \"fonts/serif.ttf\")\n"
                       "\\style(body, font-family: \"Serif\"%s)\n"
                       "\\paginate(s, width: 1.4in, height: 6in, margin: 0.1in){\\block(body){"
                       "%s%s%s%s%s}}\n",
                       cases[c].style, cases[c].text, cases[c].text, cases[c].text,
                       c == 2 ? "" : cases[c].text, c == 2 ? "" : cases[c].text) > 0);
        for (unsigned reuse = 0; reuse < 2; ++reuse)
        {
            test_allocator_state memory = {0};
            litryn_live_native_policy native = session_native;
            native.reuse_plans = reuse != 0;
            native.verify_pages = reuse != 0;
            litryn_live_policy policy = session_policy();
            policy.native = &native;
            policy.editable = true;
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(
                      test_allocator_make(&memory), 2250 + 2 * c + reuse, &policy, source,
                      strlen(source), NULL, 0, NULL, &session) == LITRYN_OK);
            CHECK(litryn_editor_session_library_supply(session, "fonts/serif.ttf", font.data,
                                                       font.length) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
            if (report.status != LITRYN_OK || report.phase != LITRYN_LIVE_READY)
                fprintf(stderr, "case %zu: status %d phase %d %.*s\n", c, (int)report.status,
                        (int)report.phase, (int)report.document.runtime.diagnostic_length,
                        report.document.diagnostic);
            CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            const size_t plain_lines = report.selected_lines;
            litryn_editor_receipt receipt;
            litryn_editor_command w = {.sequence = 1,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_STYLE_PROPERTY,
                                       .property = {.field = LITRYN_PRESENTATION_TRACKING,
                                                    .text = (const unsigned char *)cases[c].amount,
                                                    .length = 5}};
            w.style = "body";
            CHECK(litryn_editor_session_execute(session, &w, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(session_holds(session, "tracking"));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            if (report.selected_lines <= plain_lines)
                fprintf(stderr, "tracked lines %zu then %zu\n", plain_lines, report.selected_lines);
            CHECK(report.selected_lines > plain_lines);
            CHECK(variable_equals_cold(session, &report, &font));
            litryn_live_edit_target caret;
            CHECK(caret_at(session, cases[c].at, &caret));
            litryn_editor_command te = {.sequence = 2,
                                        .revision = litryn_editor_session_state(session).revision,
                                        .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                        .target = caret,
                                        .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                        .text = cases[c].typed,
                                        .length = strlen(cases[c].typed)};
            CHECK(litryn_editor_session_execute(session, &te, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
            if (report.status != LITRYN_OK || report.phase != LITRYN_LIVE_READY)
            {
                size_t n = 0;
                const unsigned char *now = litryn_editor_session_bytes(session, &n);
                fprintf(stderr, "case %zu reuse %u typed: status %d phase %d %.*s\n%.*s\n", c,
                        reuse, (int)report.status, (int)report.phase,
                        (int)report.document.runtime.diagnostic_length, report.document.diagnostic,
                        (int)n, (const char *)now);
            }
            CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(variable_equals_cold(session, &report, &font));
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *at = strstr(bytes, cases[c].amount);
            CHECK(at != NULL);
            const size_t start = (size_t)(at - bytes);
            const litryn_editor_source_change change = {start, start + 5, cases[c].changed, 5};
            litryn_editor_command e = {.sequence = 3,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                       .changes = &change,
                                       .count = 1};
            CHECK(litryn_editor_session_execute(session, &e, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(variable_equals_cold(session, &report, &font));
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
        litryn_vector_destroy(&font);
    }
    puts("PASS tracking between character units: Devanagari conjuncts and Arabic joining forms "
         "written, typed in and changed in Source, each equal to cold with kept and verified plans "
         "or none");
    return true;
}

/* `kerning: optical` (LANGUAGE §6) in Source Serif: written through the style writer's Kerning
 * field, swapped in Source for `metrics` and back (the same length: only the key's bits differ),
 * letters typed inside a narrow hyphenated paragraph whose pairs move (a break inside a moved pair
 * reshapes its halves apart), each equal to a cold session with kept and verified plans (whose
 * cold check reads every outline again, without the profile cache) or none; `optically` refused. */
static bool optical_kerning_writer_and_typing(void)
{
    static const char source[] =
        "\\font(\"Serif\", file: \"fonts/serif.ttf\")\n"
        "\\style(body, font-family: \"Serif\", hyphenate: true)\n"
        "\\paginate(s, width: 1.6in, height: 6in, margin: 0.1in){\\block(body){AVATAR To Wave: "
        "an uncharacteristically overvalued workaday voyage.}}\n";
    litryn_vector font;
    CHECK(
        read_fixture(LITRYN_TEST_ROOT "/tests/fonts/source-serif/SourceSerif4-Regular.otf", &font));
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        native.reuse_plans = reuse != 0;
        native.verify_pages = reuse != 0;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2095 + reuse,
                                                      &policy, source, strlen(source), NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(session, "fonts/serif.ttf", font.data,
                                                   font.length) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(variable_equals_cold(session, &report, &font));
        litryn_vector metric = {0};
        CHECK(litryn_editor_session_facts(session, report.revision, report.publication,
                                          16 * 1024 * 1024, &metric) == LITRYN_OK);
        litryn_editor_receipt receipt;
        litryn_editor_command c = {.sequence = 1,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_STYLE_PROPERTY,
                                   .property = {.field = LITRYN_PRESENTATION_KERNING,
                                                .text = (const unsigned char *)"optical",
                                                .length = 7}};
        c.style = "body";
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(session_holds(session, "\\style(body, kerning: optical, font-family"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(variable_equals_cold(session, &report, &font));
        litryn_vector optical = {0};
        CHECK(litryn_editor_session_facts(session, report.revision, report.publication,
                                          16 * 1024 * 1024, &optical) == LITRYN_OK);
        CHECK(optical.length != metric.length || memcmp(optical.data, metric.data, metric.length));
        /* `optical` for `metrics` in Source and back: the same range, other spacing. */
        for (size_t k = 0; k < 2; ++k)
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *at = strstr(bytes, k ? "metrics," : "optical,");
            CHECK(at != NULL);
            const size_t start = (size_t)(at - bytes);
            const litryn_editor_source_change change = {start, start + 7, k ? "optical" : "metrics",
                                                        7};
            litryn_editor_command e = {.sequence = 2 + k,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                       .changes = &change,
                                       .count = 1};
            CHECK(litryn_editor_session_execute(session, &e, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(variable_equals_cold(session, &report, &font));
            litryn_vector now = {0};
            CHECK(litryn_editor_session_facts(session, report.revision, report.publication,
                                              16 * 1024 * 1024, &now) == LITRYN_OK);
            const litryn_vector *other = k ? &metric : &optical;
            CHECK(now.length != other->length || memcmp(now.data, other->data, now.length));
            litryn_vector_destroy(&now);
        }
        litryn_vector_destroy(&metric);
        litryn_vector_destroy(&optical);
        /* Letters typed inside the hyphenated words: "AVATAR To Wave: an uncharacteristically
         * overvalued workaday voyage." after "uncharac" (27), then inside "overvalued". */
        for (size_t k = 0; k < 2; ++k)
        {
            litryn_live_edit_target caret;
            CHECK(caret_at(session, k ? 47 : 27, &caret));
            litryn_editor_command te = {.sequence = 4 + k,
                                        .revision = litryn_editor_session_state(session).revision,
                                        .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                        .target = caret,
                                        .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                        .text = "a",
                                        .length = 1};
            CHECK(litryn_editor_session_execute(session, &te, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(variable_equals_cold(session, &report, &font));
        }
        CHECK(session_holds(session, "uncharacateristically overvaalued"));
        /* A word Kerning does not take: refused before any edit. */
        c.sequence = 6;
        c.revision = litryn_editor_session_state(session).revision;
        c.property.text = (const unsigned char *)"optically";
        c.property.length = 9;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              !receipt.update.committed);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    litryn_vector_destroy(&font);
    puts("PASS kerning: optical written by the Kerning field, swapped with metrics in Source, "
         "typing in hyphenated moved pairs, each equal to cold with kept and verified plans or "
         "none; optically refused");
    return true;
}

/* The text of kerning_past_invisible_characters in one of its settings: `ahead`, the invisible
 * characters and `behind`. Its length, 0 where it has no room. */
static size_t kerned_past(char *out, size_t size, const char *setting, const char *ahead,
                          const char *between, const char *behind)
{
    const int n = snprintf(out, size,
                           "\\document(font-size: 12pt, %s)\n"
                           "\\paginate(t, width: 3in, height: 3in, margin: 0.25in){%s%s%swn mills "
                           "grind all day, and the river runs on.}\n",
                           setting, ahead, between, behind);
    return n > 0 && (size_t)n < size ? (size_t)n : 0;
}

/* The UTF-16 place in text of its byte `at`, no character of it past U+FFFF. */
static size_t units_before(const char *text, size_t at)
{
    size_t units = 0;
    for (size_t i = 0; i < at; ++i)
    {
        units += ((unsigned char)text[i] & 0xC0) != 0x80;
    }
    return units;
}

/* The stop of the session's text before the character at `logical`, or after the one that ends
 * there. */
static bool shown_stop(litryn_editor_session *session, size_t logical, bool after,
                       litryn_native_edit_stop *out)
{
    litryn_live_edit_target target;
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    return stop_target(session, logical, after, &target) &&
           litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
           litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
           litryn_native_edit_stop_get(snap.interaction, geometry.identity, target.anchor, out) ==
               LITRYN_OK;
}

/* The settings the invisible characters' kerning is read in: the face's own, by pairs alone and
 * with contexts, and the one by the letters' shapes. */
static const char *const kerned_settings[] = {"font-family: \"Tinos\"",
                                              "font-family: \"EB Garamond\"",
                                              "font-family: \"EB Garamond\", kerning: optical"};

enum
{
    KERNED_SETTINGS = sizeof(kerned_settings) / sizeof(*kerned_settings)
};

/* Kerning passes over invisible characters (a soft hyphen, a word joiner, two together): the letter
 * ahead of them is set by the one behind them. An edit on either side of them, a letter typed,
 * replaced or deleted, or one that adds or removes them, equals composing the same bytes cold,
 * whether the worker checks what it keeps of the paragraph anew or not. */
static bool kerning_past_invisible_characters(void)
{
#define WORD_JOINER "\342\201\240"
    static const char *const between[] = {"\\-", "\\-\\-", WORD_JOINER, "\\-" WORD_JOINER,
                                          WORD_JOINER "\\-"};
#undef WORD_JOINER

    enum
    {
        BETWEEN = sizeof(between) / sizeof(*between)
    };

    static const struct
    {
        const char *ahead, *behind;
        bool joined; /* With nothing between. */
    } steps[] = {{"T", "ho", false}, {"T", "o", false},   {"T", "ao", false}, {"T", "lo", false},
                 {"T", "o", false},  {"TV", "o", false},  {"T", "o", false},  {"Y", "o", false},
                 {"H", "o", false},  {"T", "o", false},   {"T", "o", true},   {"T", "o", false},
                 {"", "o", false},   {"\\-T", "o", false}};

    litryn_font_resource *const faces = session_families_open(session_usual_families, 2);
    CHECK(faces);
    size_t moved[KERNED_SETTINGS] = {0};
    for (size_t k = 0; k < 2 * BETWEEN * KERNED_SETTINGS; ++k)
    {
        case_line = (int)k;
        const char *const middle = between[k / 2 % BETWEEN];
        const char *const setting = kerned_settings[k / 2 / BETWEEN];
        const litryn_live_native_policy worker = worker_policy(k % 2);
        litryn_live_policy policy = session_policy();
        policy.native = &worker;
        char was[512];
        char now[512];
        size_t length =
            kerned_past(was, sizeof(was), setting, steps[0].ahead, middle, steps[0].behind);
        test_allocator_state memory = {0};
        litryn_editor_session *session;
        litryn_live_report report;
        CHECK(length && litryn_editor_session_create_with_files(test_allocator_make(&memory), 1937,
                                                                &policy, was, length, NULL, 0, NULL,
                                                                &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_i64 width = 0;
        for (size_t i = 1; i < sizeof(steps) / sizeof(*steps); ++i)
        {
            const size_t old = length;
            length = kerned_past(now, sizeof(now), setting, steps[i].ahead,
                                 steps[i].joined ? "" : middle, steps[i].behind);
            CHECK(length);
            /* The bytes that differ and no other. */
            size_t head = 0;
            size_t tail = 0;
            while (was[head] == now[head])
            {
                ++head;
            }
            while (tail < old - head && tail < length - head &&
                   was[old - 1 - tail] == now[length - 1 - tail])
            {
                ++tail;
            }
            const litryn_editor_source_change change = {units_before(was, head),
                                                        units_before(was, old - tail), now + head,
                                                        length - tail - head};
            const litryn_editor_command c = {.sequence = i,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                             .changes = &change,
                                             .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed &&
                  bytes_are(session, now));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            CHECK(equals_cold(session, &report));
            /* The letter ahead that no edit touched, set closer or wider by what comes behind. */
            litryn_native_edit_stop edges[2] = {0};
            CHECK(strlen(steps[i].ahead) != 1 || (shown_stop(session, 0, false, &edges[0]) &&
                                                  shown_stop(session, 1, true, &edges[1])));
            const litryn_i64 set = edges[1].x - edges[0].x;
            moved[k / 2 / BETWEEN] +=
                !strcmp(steps[i].ahead, steps[i - 1].ahead) && width && set != width;
            width = set;
            memcpy(was, now, length + 1);
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    session_families_close(faces);
    CHECK(moved[0] && moved[1] && moved[2]);
    printf("PASS edits on either side of invisible characters, kept checked anew or not, equal a "
           "cold compile; %zu, %zu and optically %zu moved the letter ahead of them alone\n",
           moved[0], moved[1], moved[2]);
    return true;
}

/* A line broken at a soft hyphen is set as its own text is: the letter it ends with is no longer
 * kerned to the one the next line starts with, though another soft hyphen stands between them, and
 * the letter it starts with is kerned past the next soft hyphen. */
static bool lines_broken_at_soft_hyphens(void)
{
    static const struct
    {
        const char *broken, *alone; /* The second paragraph holds the line in question alone. */

        struct
        {
            size_t broken, alone; /* A letter's place in either paragraph. */
        } letters[4];

        size_t count;  /* Of the letters. */
        size_t line;   /* The one they stand on in the first paragraph. */
        size_t second; /* Where the second paragraph starts. */
    } rows[] = {{"Some wo\\-T\\-only.", "T\\-only.", {{9, 0}, {12, 3}, {13, 4}, {14, 5}}, 4, 1, 17},
                {"Some T\\-\\-only.", "Some T\\-only.", {{3, 3}, {5, 5}}, 2, 0, 15}};

    litryn_font_resource *const faces = session_families_open(session_usual_families, 2);
    CHECK(faces);
    for (size_t k = 0; k < KERNED_SETTINGS * sizeof(rows) / sizeof(*rows); ++k)
    {
        case_line = (int)k;
        const size_t row = k / KERNED_SETTINGS;
        char source[512];
        const int n =
            snprintf(source, sizeof(source),
                     "\\document(font-size: 12pt, %s, align: start)\n"
                     "\\paginate(t, width: 1.2in, height: 3in, margin: 0.25in)"
                     "{%s\n\n%s}\n",
                     kerned_settings[k % KERNED_SETTINGS], rows[row].broken, rows[row].alone);
        CHECK(n > 0 && (size_t)n < sizeof(source));
        test_allocator_state memory = {0};
        const litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        litryn_live_report report;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1938, &policy,
                                                      source, (size_t)n, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        for (size_t i = 0; i < rows[row].count; ++i)
        {
            for (size_t after = 0; after < 2; ++after)
            {
                litryn_native_edit_stop broken;
                litryn_native_edit_stop alone;
                CHECK(shown_stop(session, rows[row].letters[i].broken + after, after, &broken) &&
                      shown_stop(session, rows[row].second + rows[row].letters[i].alone + after,
                                 after, &alone));
                CHECK(broken.line == rows[row].line && alone.line == 2 && broken.x == alone.x);
            }
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    session_families_close(faces);
    puts("PASS a line broken at a soft hyphen beside another is kerned as its own text is");
    return true;
}

/* The Dependencies list's instances of fonts/serif.ttf (library state's "font" facts), from the
 * session's current publication, into out ("" when absent). */
static bool serif_instances(litryn_editor_session *s, char *out, size_t size)
{
    litryn_vector json = {0};
    CHECK(litryn_editor_session_library_state(s, litryn_editor_session_state(s).revision, true,
                                              1024 * 1024, &json) == LITRYN_OK);
    CHECK(litryn_vector_append(&json, "", 1) == LITRYN_OK);
    const char *at = strstr(json.data, "\"path\":\"fonts/serif.ttf\"");
    /* The file as it describes itself, then its instances. */
    CHECK(at && strstr(at, "\"font\":{\"embedding\":\"installable\",\"family\":\"Source Serif "
                           "Variable\",\"weight\":0,\"width\":0,\"italic\":false"));
    const char *font = at ? strstr(at, "\"instances\":") : NULL;
    const char *end = font ? strstr(font, "]}") : NULL;
    out[0] = 0;
    if (end && (size_t)(end + 2 - font) < size)
    {
        memcpy(out, font, (size_t)(end + 2 - font));
        out[end + 2 - font] = 0;
    }
    litryn_vector_destroy(&json);
    return true;
}

/* The instances a cold session of s's bytes lists, which a warm one's must equal. */
static bool instances_equal_cold(litryn_editor_session *s, const litryn_vector *font,
                                 const char *expected)
{
    char warm[512], cold_list[512];
    CHECK(serif_instances(s, warm, sizeof(warm)));
    size_t length = 0;
    const unsigned char *source = litryn_editor_session_bytes(s, &length);
    litryn_live_policy policy = session_policy();
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 9, &policy,
                                                  (const char *)source, length, NULL, 0, NULL,
                                                  &cold) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(cold, "fonts/serif.ttf", font->data, font->length) ==
          LITRYN_OK);
    CHECK(litryn_editor_session_prepare(cold, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(serif_instances(cold, cold_list, sizeof(cold_list)));
    litryn_editor_session_destroy(cold);
    if (strcmp(warm, expected) || strcmp(warm, cold_list))
    {
        fprintf(stderr, "instances: warm %s cold %s expected %s\n", warm, cold_list, expected);
    }
    return !strcmp(warm, expected) && !strcmp(warm, cold_list);
}

/* Edit Style's Maths font list (library state's "maths" and "releaseMaths"): the families the
 * document declares in a file with an OpenType MATH table, each once, a text face's file none;
 * and the release's maths face only where the host supplies it. */
static bool maths_families_listed(void)
{
    static const char source[] =
        "\\font(\"STIX Two Math\", file: \"fonts/math.otf\")\n"
        "\\font(\"Serif\", file: \"fonts/serif.ttf\")\n"
        "\\style(body, font-family: \"Serif\", math-font: \"STIX Two Math\")\n"
        "\\paginate(s, width: 2.5in, height: 6in, margin: 0.25in){\\block(body){A sum "
        "\\(a + b\\) here.}}\n";
    litryn_vector math, serif;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &math));
    CHECK(
        read_fixture(LITRYN_TEST_ROOT "/examples/resources/SourceSerifVariable-Roman.ttf", &serif));
    for (unsigned release = 0; release < 2; ++release)
    {
        litryn_live_native_policy native = session_native;
        if (release)
        {
            native.math_font = (litryn_font_resource){.bytes = math.data, .length = math.length};
        }
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2081, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(session, "fonts/math.otf", math.data,
                                                   math.length) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(session, "fonts/serif.ttf", serif.data,
                                                   serif.length) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_vector json = {0};
        CHECK(litryn_editor_session_library_state(session,
                                                  litryn_editor_session_state(session).revision,
                                                  true, 1024 * 1024, &json) == LITRYN_OK);
        CHECK(litryn_vector_append(&json, "", 1) == LITRYN_OK);
        const char *at = strstr(json.data, "\"path\":\"fonts/math.otf\"");
        const char *serif_at = strstr(json.data, "\"path\":\"fonts/serif.ttf\"");
        CHECK(at && serif_at);
        const char *end = strchr(serif_at, '}');
        CHECK(strstr(at, "\"maths\":[\"STIX Two Math\"]") != NULL);
        const char *serif_maths = strstr(serif_at, "\"maths\"");
        CHECK(!serif_maths || serif_maths > end);
        CHECK((strstr(json.data, "\"releaseMaths\":\"STIX Two Math\"") != NULL) == (release != 0));
        litryn_vector_destroy(&json);
        litryn_editor_session_destroy(session);
    }
    litryn_vector_destroy(&math);
    litryn_vector_destroy(&serif);
    return true;
}

/* Variable fonts (LANGUAGE §6): a weight written through the style writer and Source edits of
 * weights compose as cold, kept and verified plans or none, whatever instances were opened before;
 * a \font that changes only its declared weight is a new set of faces, refused as cold is (3251).
 */
static bool variable_font_weights(void)
{
    static const char source[] =
        "\\font(\"Serif\", file: \"fonts/serif.ttf\")\n"
        "\\style(body, font-family: \"Serif\")\n\\style(heavy, font-weight: 800)\n"
        "\\paginate(s, width: 2.5in, height: 6in, margin: 0.25in){\\block(body){The pilots read "
        "\\format(heavy){the channel} from the colour of the \\format(font-weight: 300){water} "
        "before the tide turns.}}\n";
    litryn_vector font;
    CHECK(
        read_fixture(LITRYN_TEST_ROOT "/examples/resources/SourceSerifVariable-Roman.ttf", &font));
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        native.reuse_plans = reuse != 0;
        native.verify_pages = reuse != 0;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2071 + reuse,
                                                      &policy, source, strlen(source), NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(session, "fonts/serif.ttf", font.data,
                                                   font.length) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(variable_equals_cold(session, &report, &font));
        litryn_editor_receipt receipt;
        /* Edit style's Weight: the heavy style at 620, spelled. */
        litryn_editor_command c = {.sequence = 1,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_STYLE_PROPERTY,
                                   .property = {.field = LITRYN_PRESENTATION_STRONG,
                                                .text = (const unsigned char *)"620",
                                                .length = 3}};
        c.style = "heavy";
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(session_holds(session, "\\style(heavy, font-weight: 620)") ||
              session_holds(session, "\\style(heavy,font-weight:620)"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(variable_equals_cold(session, &report, &font));
        /* A weight out of range is refused before any edit. */
        c.sequence = 2;
        c.revision = litryn_editor_session_state(session).revision;
        c.property.text = (const unsigned char *)"1200";
        c.property.length = 4;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              !receipt.update.committed);
        /* Source edits of a weight: 300 to 850 and back, each instance opened once in this
         * session, as cold. */
        static const char *const weights[] = {"850", "300"};
        for (size_t w = 0; w < 2; ++w)
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *at = strstr(bytes, w ? "font-weight: 850" : "font-weight: 300");
            CHECK(at != NULL);
            const size_t start = (size_t)(at - bytes) + strlen("font-weight: ");
            const litryn_editor_source_change change = {start, start + 3, weights[w], 3};
            litryn_editor_command e = {.sequence = 3 + w,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                       .changes = &change,
                                       .count = 1};
            CHECK(litryn_editor_session_execute(session, &e, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(variable_equals_cold(session, &report, &font));
        }
        /* Dependencies lists the instances the text is drawn in, from the current publication and
         * equal to cold: regular, 300 and the heavy style's 620; after Undo of the last Source
         * edit, 850 instead of 300, and back after Redo, never an instance only opened earlier. */
        CHECK(instances_equal_cold(session, &font,
                                   "\"instances\":[[400,1000],[300,1000],[620,1000]]}"));
        for (size_t step = 0; step < 2; ++step)
        {
            litryn_editor_command e = {.sequence = 5 + step,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = step ? LITRYN_EDITOR_REDO : LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &e, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(instances_equal_cold(session, &font,
                                       step ? "\"instances\":[[400,1000],[300,1000],[620,1000]]}"
                                            : "\"instances\":[[400,1000],[620,1000],[850,1000]]}"));
        }
        /* The same file declared at a weight its axis lacks: a new set of faces, refused at its
         * \font as a cold compile is. */
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *at = strstr(bytes, "\"fonts/serif.ttf\")");
            CHECK(at != NULL);
            const size_t start = (size_t)(at - bytes) + strlen("\"fonts/serif.ttf\"");
            const litryn_editor_source_change change = {start, start, ", font-weight: 150", 18};
            litryn_editor_command e = {.sequence = 7,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                       .changes = &change,
                                       .count = 1};
            CHECK(litryn_editor_session_execute(session, &e, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
            CHECK(report.phase != LITRYN_LIVE_READY &&
                  report.publishing_hint == LITRYN_PUBLISHING_HINT_FONT_AXIS);
        }
        /* A \font's weight outside 100 to 900 is a problem at the value (3252), the option left
         * out (LANGUAGE "Problems and their stand-ins"). */
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *at = strstr(bytes, "font-weight: 150");
            CHECK(at != NULL);
            const size_t start = (size_t)(at - bytes) + strlen("font-weight: ");
            const litryn_editor_source_change change = {start, start + 3, "950", 3};
            litryn_editor_command e = {.sequence = 8,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                       .changes = &change,
                                       .count = 1};
            CHECK(litryn_editor_session_execute(session, &e, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
            litryn_editor_problem listed[4];
            CHECK(litryn_editor_session_problems_from(session, 0, listed, 4) == 1 &&
                  listed[0].code ==
                      LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_FONT_WEIGHT &&
                  listed[0].from == start && listed[0].to == start + 3);
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    litryn_vector_destroy(&font);
    puts(
        "PASS variable fonts: weights written and edited compose as cold, reuse or none; the "
        "instances in use listed as cold's after edits, Undo and Redo; a \\font "
        "declaring a weight its axis lacks is a new set, refused (3251), one outside 100 to 900 at "
        "the value (3252)");
    return true;
}

/* A catalogue family given on first use (litryn_live_native_policy.load_catalogue): a host reading
 * its files only then. */
typedef struct catalogue_host
{
    litryn_live_native_policy *native;
    size_t calls, family;
    bool gives;
} catalogue_host;

static void give_family(void *user, size_t family)
{
    catalogue_host *const host = user;
    ++host->calls;
    host->family = family;
    size_t failed;
    if (host->gives)
    {
        (void)litryn_font_catalogue_read(litryn_allocator_system(),
                                         LITRYN_TEST_ROOT "/dependencies/fonts", family,
                                         host->native->catalogue, &failed);
    }
}

/* The UTF-16 units whole UTF-8 text holds, as the editor counts positions. */
static size_t units_of(const char *bytes, size_t length)
{
    size_t units = 0;
    for (size_t i = 0; i < length; ++i)
    {
        const unsigned char b = (unsigned char)bytes[i];
        units += (size_t)((b & 0xC0u) != 0x80u) + (size_t)(b >= 0xF0u);
    }
    return units;
}

/* The byte a UTF-16 position of whole UTF-8 text stands at. */
static size_t byte_of_unit(const char *bytes, size_t length, size_t unit)
{
    size_t at = 0;
    while (at < length && (units_of(bytes, at + 1) <= unit || (bytes[at] & 0xC0) == 0x80))
    {
        ++at;
    }
    return at;
}

/* Whether the session lists one missing font (3421) at each of `at`'s bytes, NULL ending them, and
 * no other problem, and the page marks what it shows of them: a face its family has not at its
 * first text, each character no font holds where it is set, a family's name nowhere, nor the
 * `\include` of a file naming one. */
static bool missing_fonts_at(litryn_editor_session *s, const char *const *at, size_t count)
{
    size_t length = 0;
    const char *bytes = (const char *)litryn_editor_session_bytes(s, &length);
    litryn_live_snapshot snap;
    litryn_editor_problem listed[8];
    CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK);
    const size_t found = litryn_editor_session_problems_from(s, 0, listed, 8);
    CHECK(found <= 8);
    size_t expected = 0;
    size_t boxes = 0;
    bool same = true;
    for (; expected < count && at[expected]; ++expected)
    {
        const size_t n = strlen(at[expected]);
        const bool characters = (unsigned char)at[expected][0] >= 0xF0; /* Of four bytes each. */
        const bool words = !characters && at[expected][0] != '"' && at[expected][0] != '\\';
        bool told = false;
        for (size_t i = 0; i < found; ++i)
        {
            const size_t from = byte_of_unit(bytes, length, listed[i].from);
            told |= listed[i].code ==
                        LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_MISSING_FONT &&
                    byte_of_unit(bytes, length, listed[i].to) - from == n &&
                    !memcmp(bytes + from, at[expected], n) && listed[i].marked == words &&
                    (!words || listed[i].page == 0);
        }
        boxes += characters ? n / 4 : 0;
        same &= told;
    }
    const size_t marked = test_stand_ins(snap.inspection);
    if (same && found == expected && marked == boxes)
    {
        return true;
    }
    fprintf(stderr,
            "%zu missing fonts and %zu boxes expected, %zu problems and %zu boxes in:\n%.*s\n",
            expected, boxes, found, marked, (int)length, bytes);
    for (size_t i = 0; i < found; ++i)
    {
        const size_t from = byte_of_unit(bytes, length, listed[i].from);
        const size_t to = byte_of_unit(bytes, length, listed[i].to);
        fprintf(stderr, "  %zu at %zu..%zu [%.*s] marked %d page %zu\n", listed[i].code, from, to,
                (int)(to - from), bytes + from, listed[i].marked, listed[i].page);
    }
    return false;
}

/* The session asks for a catalogue family (docs/LANGUAGE.md "Font catalogue") only for a document
 * naming it, once, then composes as a cold session given the family from the start; a host that
 * cannot give it leaves the text in the default family, the missing font told where it is named,
 * and it is asked again by the next preparation. A family the document declares is its own faces:
 * the catalogue is not asked. */
static bool catalogue_family_on_first_use(void)
{
#define CF_PAGE "\\paginate(s,width:3in,height:3in,margin:0.25in)"
    static const char plain[] = CF_PAGE "{Lead, no family named.}\n";
    static const char named[] =
        "\\style(basic, font-family: \"EB Garamond\")\n"
        "\\document(style: basic)\n" CF_PAGE "{Lead \\emph{italic} \\strong{bold} tail.}\n";
    static const char declared[] = "\\font(\"EB Garamond\", file: \"a.ttf\")\n"
                                   "\\style(basic, font-family: \"EB Garamond\")\n"
                                   "\\document(style: basic)\n" CF_PAGE "{Lead tail.}\n";
    /* Nine declared families of 120 bytes before it, a list longer than 1024 bytes, read whole. */
    char listed[4096];
    size_t listed_length = 0;
    for (unsigned k = 0; k < 9; ++k)
    {
        memcpy(listed + listed_length, "\\font(\"", 7);
        memset(listed + listed_length + 7, 'a' + (int)k, 120);
        memcpy(listed + listed_length + 127, "\", file: \"a.ttf\")\n", 18);
        listed_length += 145;
    }
    listed_length += (size_t)snprintf(listed + listed_length, sizeof(listed) - listed_length,
                                      "\\style(basic, font-family: [");
    for (unsigned k = 0; k < 9; ++k)
    {
        listed[listed_length++] = '"';
        memset(listed + listed_length, 'a' + (int)k, 120);
        listed_length += 120;
        memcpy(listed + listed_length, "\", ", 3);
        listed_length += 3;
    }
    listed_length +=
        (size_t)snprintf(listed + listed_length, sizeof(listed) - listed_length,
                         "\"EB Garamond\"])\n\\document(style: basic)\n" CF_PAGE "{Lead tail.}\n");
#undef CF_PAGE
    const size_t garamond =
        litryn_font_catalogue_find((const unsigned char *)"EB Garamond", sizeof("EB Garamond") - 1);
    CHECK(garamond != SIZE_MAX &&
          litryn_font_catalogue_find((const unsigned char *)"eb garamond",
                                     sizeof("eb garamond") - 1) == SIZE_MAX &&
          litryn_font_catalogue_find((const unsigned char *)"Garamond", 8) == SIZE_MAX);
    /* The declared face is Tinos's, under the catalogue family's name. */
    litryn_vector tinos;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/tinos/Tinos-Regular.ttf", &tinos));
    const litryn_live_file file = {"a.ttf", 5, tinos.data, tinos.length};
    const size_t slots = litryn_font_catalogue_face_count();
    litryn_font_resource *faces = NULL;
    CHECK(litryn_allocate(litryn_allocator_system(), slots * sizeof(*faces),
                          _Alignof(litryn_font_resource), (void **)&faces) == LITRYN_OK);
    for (unsigned gives = 0; gives < 2; ++gives)
    {
        memset(faces, 0, slots * sizeof(*faces));
        litryn_live_native_policy native = session_native;
        native.catalogue = faces;
        catalogue_host host = {.native = &native, .gives = gives != 0};
        native.load_catalogue = give_family;
        native.load_catalogue_user = &host;
        const char *const sources[] = {plain, declared, named, named, listed};
        const size_t lengths[] = {sizeof(plain) - 1, sizeof(declared) - 1, sizeof(named) - 1,
                                  sizeof(named) - 1, listed_length};
        for (size_t k = 0; k < 5; ++k)
        {
            const size_t before = host.calls;
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.native = &native;
            policy.editable = true;
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(
                      test_allocator_make(&memory), 2201 + k, &policy, sources[k], lengths[k],
                      &file, k == 1 || k == 4, NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
            if (k < 2)
            {
                CHECK(host.calls == 0 && report.phase == LITRYN_LIVE_READY);
            }
            else if (gives)
            {
                CHECK(host.calls == 1 && host.family == garamond);
                /* The cold session is given the family from the start (and has no files, which
                 * the long list's declared faces need). */
                const litryn_live_native_policy saved = session_native;
                session_native.catalogue = faces;
                const bool same = k == 4 || equals_cold(session, &report);
                session_native = saved;
                CHECK(report.phase == LITRYN_LIVE_READY && same);
            }
            else
            {
                CHECK(host.calls == before + 1 && report.phase == LITRYN_LIVE_READY &&
                      report.status == LITRYN_OK);
                CHECK(missing_fonts_at(session, &(const char *){"\"EB Garamond\""}, 1));
                /* Had after all, as back online: the same revision composes with it. */
                host.gives = true;
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
                CHECK(host.calls == before + 2 && missing_fonts_at(session, NULL, 0));
                const litryn_live_native_policy saved = session_native;
                session_native.catalogue = faces;
                const bool same = k == 4 || equals_cold(session, &report);
                session_native = saved;
                CHECK(same);
                host.gives = false;
                litryn_font_catalogue_release(litryn_allocator_system(), faces);
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
        litryn_font_catalogue_release(litryn_allocator_system(), faces);
    }
    litryn_deallocate(litryn_allocator_system(), faces, slots * sizeof(*faces),
                      _Alignof(litryn_font_resource));
    litryn_vector_destroy(&tinos);
    puts("PASS a catalogue family given on first use: asked for once, only by a document naming "
         "it and declaring no face of that name (after nine of 120 bytes too), composed as "
         "a cold session with it, and its text set in another, the missing font told at the name, "
         "asked again while a host cannot give it");
    return true;
}

/* The maths face given when first asked for, as the session's host gives it. */
typedef struct maths_host
{
    litryn_live_native_policy *native;
    const litryn_vector *face;
} maths_host;

static void give_maths(void *user)
{
    maths_host *const host = user;
    host->native->math_font =
        (litryn_font_resource){.bytes = host->face->data, .length = host->face->length};
}

/* The first record of a session's list that is not the other's, by code, range and mark; `count`
 * for none. */
static size_t problems_differ(const litryn_editor_problem *a, const litryn_editor_problem *b,
                              size_t count)
{
    size_t i = 0;
    while (i < count && a[i].code == b[i].code && a[i].from == b[i].from && a[i].to == b[i].to &&
           a[i].marked == b[i].marked && a[i].page == b[i].page && a[i].frame == b[i].frame &&
           !memcmp(a[i].box, b[i].box, sizeof(a[i].box)))
    {
        ++i;
    }
    return i;
}

/* The session's facts and the problems it lists equal those of a cold session of its bytes and
 * `files` under `policy`. */
static bool facts_cold(litryn_editor_session *s, const litryn_live_report *warm_report,
                       const litryn_live_policy *policy, const litryn_live_file *files,
                       size_t count)
{
    size_t length = 0;
    const unsigned char *source = litryn_editor_session_bytes(s, &length);
    test_allocator_state memory = {0};
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 7, policy,
                                                  (const char *)source, length, files, count, NULL,
                                                  &cold) == LITRYN_OK);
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
    litryn_editor_problem told[2][16];
    const size_t problems = litryn_editor_session_problems_from(s, 0, told[0], 16);
    CHECK(problems <= 16);
    const bool listed = problems == litryn_editor_session_problems_from(cold, 0, told[1], 16) &&
                        problems_differ(told[0], told[1], problems) == problems;
    litryn_editor_session_destroy(cold);
    CHECK(!memory.live_count);
    return same && listed;
}

/* What a document asks of its fonts under edits (PUBLISHING "What the host is asked for"): an edit
 * writing a `font-family` the catalogue holds asks for that family, one writing code for the code
 * family, one writing maths for the maths face and one using a library for the family that names,
 * and each edit removing them, or only typing, is composed as a cold session given those faces from
 * the start; with the graph that answers verified against a fresh one at every revision, and
 * without. */
static bool font_questions_follow_edits(void)
{
    static const char source[] = "\\paginate(s,width:3in,height:3in,margin:0.25in){First words "
                                 "here.\n\nSecond words here.}\n";
    const size_t garamond =
        litryn_font_catalogue_find((const unsigned char *)"EB Garamond", sizeof("EB Garamond") - 1);
    const size_t code =
        litryn_font_catalogue_find((const unsigned char *)LITRYN_PUBLICATION_CODE_FAMILY,
                                   sizeof(LITRYN_PUBLICATION_CODE_FAMILY) - 1);
    const size_t crimson =
        litryn_font_catalogue_find((const unsigned char *)"Crimson Pro", sizeof("Crimson Pro") - 1);
    CHECK(garamond != SIZE_MAX && code != SIZE_MAX && crimson != SIZE_MAX);
#define USE "\\use(house, file: \"house.litryn\")\n"
    static const char house[] = "\\style(lead, font-family: \"Crimson Pro\")\n";
    static const litryn_live_file library = {"house.litryn", sizeof("house.litryn") - 1, house,
                                             sizeof(house) - 1};
    const size_t slots = litryn_font_catalogue_face_count();
    litryn_font_resource *faces = NULL;
    CHECK(litryn_allocate(litryn_allocator_system(), slots * sizeof(*faces),
                          _Alignof(litryn_font_resource), (void **)&faces) == LITRYN_OK);
    litryn_vector stix;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &stix));

    /* Each edit: the bytes replaced, their replacement, the catalogue family it asks for, if
     * any, and whether it asks for the maths face. */
    const struct
    {
        const char *from, *to;
        size_t family;
        bool maths;
    } edits[] = {
        {"First words", "First word", SIZE_MAX, false},
        {"Second words", "Second \\format(font-family: \"EB Garamond\"){words}", garamond, false},
        {"First word", "First wordy", SIZE_MAX, false},
        {"wordy here.", "wordy \\(a^2 + b^2\\) here.", SIZE_MAX, true},
        {"\\format(font-family: \"EB Garamond\"){words}", "words", SIZE_MAX, false},
        {"Second words", "Second \\verb{words}", code, false},
        {" \\(a^2 + b^2\\)", "", SIZE_MAX, false},
        {"\\verb{words}", "wordz", SIZE_MAX, false},
        {"\\paginate(s", USE "\\paginate(s", crimson, false},
        {"wordz", "words", SIZE_MAX, false},
        {USE, "", SIZE_MAX, false},
    };

#undef USE

    for (unsigned verify = 0; verify < 2; ++verify)
    {
        memset(faces, 0, slots * sizeof(*faces));
        /* As the editor's worker runs, its pages reused or verified. */
        litryn_live_native_policy native = worker_policy(verify != 0);
        native.catalogue = faces;
        native.math_font = (litryn_font_resource){0};
        catalogue_host host = {.native = &native, .gives = true};
        native.load_catalogue = give_family;
        native.load_catalogue_user = &host;
        maths_host maths = {.native = &native, .face = &stix};
        native.load_math_font = give_maths;
        native.load_math_font_user = &maths;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        policy.document.baseline.code_family = LITRYN_PUBLICATION_CODE_FAMILY;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2301 + verify,
                                                      &policy, source, sizeof(source) - 1, &library,
                                                      1, NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
        CHECK(report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(host.calls == 0 && !native.math_font.length);
        for (size_t k = 0; k < sizeof(edits) / sizeof(*edits); ++k)
        {
            const size_t families = host.calls;
            const bool had_maths = native.math_font.length != 0;
            CHECK(replace_in(session, edits[k].from, edits[k].to, 10 + k, &report));
            CHECK(host.calls == families + (edits[k].family != SIZE_MAX));
            CHECK(edits[k].family == SIZE_MAX || host.family == edits[k].family);
            CHECK(had_maths || (native.math_font.length != 0) == edits[k].maths);
            /* The cold session is given the families and the maths face from the start. */
            litryn_live_native_policy cold_native = session_native;
            cold_native.catalogue = faces;
            cold_native.math_font = native.math_font;
            litryn_live_policy cold = session_policy();
            cold.native = &cold_native;
            cold.document.baseline.code_family = LITRYN_PUBLICATION_CODE_FAMILY;
            CHECK(facts_cold(session, &report, &cold, &library, 1));
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
        litryn_font_catalogue_release(litryn_allocator_system(), faces);
    }
    litryn_deallocate(litryn_allocator_system(), faces, slots * sizeof(*faces),
                      _Alignof(litryn_font_resource));
    litryn_vector_destroy(&stix);
    puts(
        "PASS what the fonts are asked follows edits: a family written, or named in a library that "
        "is used, asks for it, code for the code family and maths for its face, each edit adding, "
        "removing or only typing composed as a cold session given them, verified against a fresh "
        "graph and not");
    return true;
}

/* One edit of a document with fonts it does not have: every `from` replaced by `to` in one Undo
 * step, and where the missing fonts (3421) are told then, NULL ending them. */
typedef struct font_step
{
    const char *from, *to;
    const char *at[3];
} font_step;

/* Runs the steps, then takes each back: at every one the text is set and marked, the missing fonts
 * told as stated, and all of it as a cold session of the same bytes and files has it. */
static bool font_steps(const char *source, const litryn_live_file *files, size_t file_count,
                       const font_step *steps, size_t count)
{
    for (unsigned verify = 0; verify < 2; ++verify)
    {
        /* As the editor's worker runs, its pages reused or verified. */
        litryn_live_native_policy native = worker_policy(verify != 0);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *s;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2401 + verify,
                                                      &policy, source, strlen(source), files,
                                                      file_count, NULL, &s) == LITRYN_OK);
        for (size_t k = 0; k < 2 * count + 1; ++k)
        {
            litryn_editor_command c = {.sequence = k + 1,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_source_change changes[4];
            if (k && k <= count)
            {
                const font_step *step = &steps[k - 1];
                const char *bytes = (const char *)litryn_editor_session_bytes(s, &(size_t){0});
                for (const char *at = strstr(bytes, step->from); at;
                     at = strstr(at + strlen(step->from), step->from))
                {
                    CHECK(c.count < 4);
                    const size_t from = units_of(bytes, (size_t)(at - bytes));
                    changes[c.count++] = (litryn_editor_source_change){
                        from, from + units_of(step->from, strlen(step->from)), step->to,
                        strlen(step->to)};
                }
                CHECK(c.count);
                c.kind = LITRYN_EDITOR_SOURCE_EDIT;
                c.changes = changes;
            }
            litryn_editor_receipt receipt;
            CHECK(!k || (litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                         receipt.status == LITRYN_OK && receipt.update.committed));
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            const size_t standing = k <= count ? k : 2 * count - k;
            CHECK(missing_fonts_at(s, standing ? steps[standing - 1].at : NULL, standing ? 3 : 0));
            const litryn_live_policy cold = session_policy();
            CHECK(facts_cold(s, &report, &cold, files, file_count));
        }
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

/* A page's problems, those told by the text's fonts among them, with each allocation of its
 * preparation failing in turn, after an `o` typed or deleted behind them: the preparation fails
 * with it or lists them all, and the next one lists them all. */
static bool problems_out_of_memory(void)
{
    /* A character no font holds, in the text and in a header two pages repeat, a family there is
     * not and a control character, which is no font's to hold. */
    static const char source[] =
        "\\document(header: {Head \xF0\x9F\x98\x80})\n"
        "\\paginate(s, width: 3in, height: 3in, margin: 0.75in)"
        "{\\format(font-family: \"Absent\"){One} \xF0\x9F\x98\x81 \x02 two.\n\n"
        "\\break(kind: page)\n\nThree \\strong{four}.}\n";
    const size_t count = 4;
    litryn_live_native_policy native = worker_policy(false);
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    policy.editable = true;
    litryn_editor_session *s;
    litryn_live_report report;
    litryn_editor_problem listed[8], found[8];
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2411, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY &&
          litryn_editor_session_problems_from(s, 0, listed, 8) == count);
    const size_t step = test_size_reduced() ? 37 : 1;
    size_t sites = 0, refused = 0;
    for (size_t fail = 1, sequence = 1; !sites; fail += step)
    {
        const char *bytes = (const char *)litryn_editor_session_bytes(s, &(size_t){0});
        const char *two = strstr(bytes, " two");
        CHECK(two);
        const size_t at = units_of(bytes, (size_t)(two - bytes)) + 4;
        const litryn_editor_source_change change = {at, at + (two[4] == 'o'), "o", two[4] != 'o'};
        const litryn_editor_command c = {.sequence = sequence++,
                                         .revision = litryn_editor_session_state(s).revision,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &change,
                                         .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        const size_t before = memory.attempts;
        memory.fail_on_attempt = before + fail;
        litryn_result r = litryn_editor_session_prepare(s, &report);
        sites = memory.attempts < memory.fail_on_attempt ? memory.attempts - before : 0;
        memory.fail_on_attempt = 0;
        for (unsigned again = 0; again < 2; ++again)
        {
            const bool ready = r == LITRYN_OK && report.phase == LITRYN_LIVE_READY;
            CHECK(ready || (!sites && !again));
            CHECK(!ready || (litryn_editor_session_problems_from(s, 0, found, 8) == count &&
                             problems_differ(listed, found, count) == count));
            refused += !ready;
            r = litryn_editor_session_prepare(s, &report);
        }
    }
    const litryn_live_policy cold = session_policy();
    CHECK(refused && facts_cold(s, &report, &cold, NULL, 0));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    printf("PASS a page's %zu problems out of memory: of %zu allocations of a preparation %zu "
           "refuse it, the rest and the next one list them all\n",
           count, sites, refused);
    return true;
}

/* Text whose family, face or character the document has not is set all the same (LANGUAGE
 * "Selection"), the missing font told once: a family's name at \document typed letter by letter,
 * a character no font holds typed and deleted and edited before, a family's bold it has not, a
 * declared family renamed, at its \font alone and with its uses in one edit, and a file naming a
 * family there is not included, at whose \include it is told, and left out again. */
static bool missing_fonts_follow_edits(void)
{
#define MF_PAGE "\\paginate(s, width: 3in, height: 3in, margin: 0.25in)"
    static const char plain[] = "\\document(font-family: \"Tinos\")\n" MF_PAGE
                                "{First words here.\n\nSecond \\strong{words} here.}\n";
    static const font_step typed[] = {
        {"\"Tinos\"", "\"N\"", {"\"N\""}},
        {"\"N\"", "\"No\"", {"\"No\""}},
        {"\"No\"", "\"Nos\"", {"\"Nos\""}},
        {"First words", "First wordy", {"\"Nos\""}},
        {"\"Nos\"", "[\"Nos\", \"Tinos\"]", {"\"Nos\""}},
        {"[\"Nos\", \"Tinos\"]", "\"Tinos\"", {NULL}},
        {"Second ", "Second \xF0\x9F\x98\x80 ", {"\xF0\x9F\x98\x80"}},
        {"First wordy", "First word", {"\xF0\x9F\x98\x80"}},
        {"\xF0\x9F\x98\x80",
         "\xF0\x9F\x98\x80\xF0\x9F\x98\x80",
         {"\xF0\x9F\x98\x80\xF0\x9F\x98\x80"}},
        {"\xF0\x9F\x98\x80\xF0\x9F\x98\x80 ", "", {NULL}},
        {"here.}", "\\format(font-family: \"Absent\"){here}.}", {"\"Absent\""}},
    };
    CHECK(font_steps(plain, NULL, 0, typed, sizeof(typed) / sizeof(typed[0])));
    litryn_vector tinos;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/tinos/Tinos-Regular.ttf", &tinos));
    const litryn_live_file file = {"a.ttf", 5, tinos.data, tinos.length};
    static const char declared[] =
        "\\font(\"One\", file: \"a.ttf\")\n"
        "\\document(font-family: \"One\")\n" MF_PAGE "{First words here.\n\nSecond words here.}\n";
    static const font_step renamed[] = {
        {"\"One\"", "\"Two\"", {NULL}},
        {"\\font(\"Two\"", "\\font(\"Tw\"", {"\"Two\""}},
        {"\\font(\"Tw\"", "\\font(\"T\"", {"\"Two\""}},
        {"\\font(\"T\"", "\\font(\"Two\"", {NULL}},
        {"Second words", "Second \\strong{words}", {"words"}},
        {"file: \"a.ttf\"", "file: \"a.ttf\", font-weight: 700", {"First words here."}},
    };
    CHECK(font_steps(declared, &file, 1, renamed, sizeof(renamed) / sizeof(renamed[0])));
#define MF_INCLUDE "\\include(\"chapter.litryn\")"
    static const char chapter[] = "\\paginate(t, width: 3in, height: 3in, margin: 0.25in)"
                                  "{\\format(font-family: \"Absent\"){Third} words here.}\n";
    static const litryn_live_file part = {"chapter.litryn", sizeof("chapter.litryn") - 1, chapter,
                                          sizeof(chapter) - 1};
    static const char book[] = "\\document(font-family: \"Tinos\")\n" MF_PAGE
                               "{First words here.\n\nSecond words here.}\n";
    static const font_step included[] = {
        {"\\paginate(s", MF_INCLUDE "\n\\paginate(s", {MF_INCLUDE}},
        {"First words", "The first words", {MF_INCLUDE}},
        {"\\document", "\\let(x: 1)\n\\document", {MF_INCLUDE}},
        {MF_INCLUDE "\n", "", {NULL}},
        {"The first words", "The words", {NULL}},
    };
    CHECK(font_steps(book, &part, 1, included, sizeof(included) / sizeof(included[0])));
#undef MF_INCLUDE
#undef MF_PAGE
    litryn_vector_destroy(&tinos);
    puts("PASS missing fonts follow edits: a family's name typed letter by letter, a character no "
         "font holds, a face its family has not, a family renamed at its declaration and a file "
         "included that names one there is not leave the text set, each told once and as a cold "
         "session tells it, back again by Undo");
    return true;
}

/* `text-stroke` (LANGUAGE §5) under edits: Styles' property command sets a style's stroke, a
 * Source edit replaces it, another makes it overprint (its ink alone changes), a third removes
 * both; each proof is byte-identical to a cold open of the same bytes, with plans and pages reused
 * and verified and without reuse, and each edit changes it. */
static bool text_stroke_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\style(lead,color:(r:180,g:80,b:40))\n"
        "\\document(style:basic)\n"
        "\\paginate(t,width:4in,height:3in,margin:0.5in){\\block(lead){Outlined words.}\n\n"
        "Plain words.}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2211 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[5] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[0]) == LITRYN_OK);
        static const char line[] = "(width: 1pt)";
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_STYLE_PROPERTY,
                                   .property = {.field = LITRYN_PRESENTATION_TEXT_STROKE,
                                                .text = (const unsigned char *)line,
                                                .length = sizeof(line) - 1}};
        c.style = "lead";
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(session_holds(s, "\\style(lead,text-stroke:(width:1pt),color:(r:180,g:80,b:40))"));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[1]) == LITRYN_OK);
        CHECK(table_source_edit(s, "(width:1pt)", "(paint: black, width: 2pt, join: round)", 2,
                                &report));
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[2]) == LITRYN_OK);
        /* Only the stroke's ink changes: the black stroke overprints. */
        CHECK(table_source_edit(s, "\\style(lead,", "\\style(lead,overprint:stroke,", 3, &report));
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[3]) == LITRYN_OK);
        CHECK(table_source_edit(
            s, "overprint:stroke,text-stroke:(paint: black, width: 2pt, join: round),", "", 4,
            &report));
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[4]) == LITRYN_OK);
        /* Each stroke its own proof; removed, the first again. */
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(proofs[i].length != proofs[i + 1].length ||
                  memcmp(proofs[i].data, proofs[i + 1].data, proofs[i + 1].length));
        }
        CHECK(proofs[4].length == proofs[0].length &&
              !memcmp(proofs[4].data, proofs[0].data, proofs[0].length));
        for (size_t i = 0; i < 5; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* Underlines and overlines skip ink (LANGUAGE §5): a style's underline
 * cut round "Jumpy gypsy"'s descenders; Styles' underline command writes `(skip: false)` (drawn
 * whole), typing adds descenders, a Source edit cuts it again with an offset, an overline over
 * accents is added, and Styles' command writes `true` back. Each proof is byte-identical to a cold
 * open of the same bytes, with plans and pages reused and verified and without reuse, and each
 * edit changes it. */
static bool skip_ink_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\style(lead,underline:true)\n"
        "\\document(style:basic)\n"
        "\\paginate(t,width:4in,height:3in,margin:0.5in){\\block(lead){Jumpy gypsy quay.}\n\n"
        "Plain words.}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2258 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[6] = {0};
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[0]) == LITRYN_OK);
        static const char whole[] = "(skip: false)";
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_STYLE_PROPERTY,
                                   .property = {.field = LITRYN_PRESENTATION_UNDERLINE,
                                                .text = (const unsigned char *)whole,
                                                .length = sizeof(whole) - 1}};
        c.style = "lead";
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(session_holds(s, "\\style(lead,underline:(skip:false))"));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[1]) == LITRYN_OK);
        CHECK(table_source_edit(s, "gypsy quay", "gypsy pygmy quay", 2, &report));
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[2]) == LITRYN_OK);
        CHECK(table_source_edit(s, "(skip:false)", "(skip: true, offset: 2pt)", 3, &report));
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[3]) == LITRYN_OK);
        CHECK(table_source_edit(s, "Plain words.",
                                "\\format(overline:true){\xc3\x85ngstr\xc3\xb6m} words.", 4,
                                &report));
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[4]) == LITRYN_OK);
        c = (litryn_editor_command){
            .sequence = 5,
            .revision = litryn_editor_session_state(s).revision,
            .kind = LITRYN_EDITOR_STYLE_PROPERTY,
            .property = {.field = LITRYN_PRESENTATION_UNDERLINE, .boolean = true}};
        c.style = "lead";
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(session_holds(s, "\\style(lead,underline:true)"));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[5]) == LITRYN_OK);
        for (size_t i = 0; i < 5; ++i)
        {
            CHECK(proofs[i].length != proofs[i + 1].length ||
                  memcmp(proofs[i].data, proofs[i + 1].data, proofs[i + 1].length));
        }
        for (size_t i = 0; i < 6; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* Gradient text (LANGUAGE §5) under edits: Styles' colour command names a `\\let` gradient, a
 * Source edit changes only its frame's height (the span moves, no glyph does), another one stop,
 * a third gives the text a colour again; each proof is byte-identical to a cold open of the same
 * bytes, with plans and pages reused and verified and without reuse, and each edit changes it. */
static bool gradient_text_editing(void)
{
    static const char source[] =
        "\\let(dusk:\\linear-gradient([(r:255,g:150,b:60),(r:150,g:70,b:230)],angle:90deg))\n"
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\style(lead,color:(r:180,g:80,b:40))\n"
        "\\document(style:basic)\n"
        "\\paginate(t,width:4in,height:3in,margin:0.5in){\\block(lead){Glowing words.}\n\n"
        "Plain words.}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2213 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[5] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[0]) == LITRYN_OK);
        litryn_editor_command c = {
            .sequence = 1,
            .revision = 1,
            .kind = LITRYN_EDITOR_STYLE_PROPERTY,
            .property = {.field = LITRYN_PRESENTATION_COLOR,
                         .size = {.absolute = {0, 1, false}, .em = {0, 1, false}},
                         .text = (const unsigned char *)"dusk",
                         .length = 4}};
        c.style = "lead";
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(session_holds(s, "\\style(lead,color:dusk)"));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[1]) == LITRYN_OK);
        /* The frame's height alone: its text stands where it stood, its gradient spans more. */
        CHECK(table_source_edit(s, "height:3in", "height:4in", 2, &report));
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[2]) == LITRYN_OK);
        /* One stop. */
        CHECK(table_source_edit(s, "(r:150,g:70,b:230)", "(r:40,g:70,b:230)", 3, &report));
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[3]) == LITRYN_OK);
        CHECK(table_source_edit(s, "color:dusk", "color:(r:180,g:80,b:40)", 4, &report));
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[4]) == LITRYN_OK);
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(proofs[i].length != proofs[i + 1].length ||
                  memcmp(proofs[i].data, proofs[i + 1].data, proofs[i + 1].length));
        }
        for (size_t i = 0; i < 5; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* The spot inks a PDF fills with, in the order it sets them, a space between two: each `/spN cs` by
 * the name of the separation its page gives that space. */
static bool inks_painted(const litryn_vector *pdf, char *out, size_t size)
{
    litryn_vector plain;
    CHECK(pdf_streams_expand(pdf->data, pdf->length, &plain));
    const unsigned char *bytes = plain.data;
    const unsigned char *end = bytes + plain.length;
    size_t length = 0;
    out[0] = 0;
    for (const unsigned char *at = bytes; (at = pdf_streams_find(at, end, "/sp")) != NULL; ++at)
    {
        size_t digits = 0;
        while (at + 7 + digits < end && isdigit(at[3 + digits]))
        {
            ++digits;
        }
        if (!digits || at + 7 + digits > end || memcmp(at + 3 + digits, " cs ", 4))
        {
            continue;
        }
        char space[48];
        CHECK(digits < 8 && snprintf(space, sizeof(space), "%.*s [/Separation /", (int)digits + 3,
                                     (const char *)at) < (int)sizeof(space));
        const unsigned char *name = pdf_streams_find(bytes, end, space);
        CHECK(name);
        name += strlen(space);
        const unsigned char *after = memchr(name, ' ', (size_t)(end - name));
        CHECK(after && length + (size_t)(after - name) + 2 <= size);
        if (length)
        {
            out[length++] = ' ';
        }
        memcpy(out + length, name, (size_t)(after - name));
        length += (size_t)(after - name);
        out[length] = 0;
    }
    litryn_vector_destroy(&plain);
    return true;
}

/* Whether `edits`, each its first text replaced by its second, give what a cold open of the same
 * bytes gives, made one after another in an open `source`: after the open and each edit the PDF
 * proof is byte-identical and the facts are equal, with nothing reused, with what the editor's
 * worker reuses, and with that verified; and each edit changes the proof. `inks`, unless NULL, are
 * the spot inks the PDF paints in (inks_painted) after the open and after each edit. */
static bool edited_as_cold(const char *source, const char *const (*edits)[2], size_t count,
                           const char *const *inks)
{
    const litryn_live_native_policy saved = session_native;
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        session_native = saved;
        if (mode)
        {
            session_native = worker_policy(mode == 2);
        }
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2230 + mode,
                                                      &policy, source, strlen(source), NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector last = {0};
        for (size_t k = 0; k <= count; ++k)
        {
            if (k)
            {
                CHECK(table_source_edit(s, edits[k - 1][0], edits[k - 1][1], k, &report));
            }
            CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
            litryn_vector proof = {0};
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024, false,
                                              &proof) == LITRYN_OK);
            CHECK(!k || proof.length != last.length || memcmp(proof.data, last.data, last.length));
            if (inks)
            {
                char painted[256];
                CHECK(inks_painted(&proof, painted, sizeof(painted)));
                if (strcmp(painted, inks[k]))
                {
                    fprintf(stderr, "mode %u edit %zu: inks %s, not %s\n", mode, k, painted,
                            inks[k]);
                }
                CHECK(!strcmp(painted, inks[k]));
            }
            litryn_vector_destroy(&last);
            last = proof;
        }
        litryn_vector_destroy(&last);
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* Three paragraphs each in a gradient of its own, plain ones between, under edits that type in a
 * plain one, add a paragraph in a fourth gradient before the last two, split a paragraph in one,
 * take the added one away and give the first one's a new stop. */
static bool paragraph_gradients_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style:basic)\n"
        "\\paginate(t,width:4in,height:3in,margin:0.5in){"
        "\\color(\\linear-gradient([(r:200,g:0,b:0),black])){Red words.}\n\nPlain words.\n\n"
        "\\block(color:\\linear-gradient([(r:0,g:200,b:0),black])){Green words.}\n\nMore words.\n\n"
        "\\color(\\linear-gradient([(r:0,g:0,b:200),black])){Blue words.}\n\nLast words.}\n";
    static const char *const edits[][2] = {
        {"Plain words.", "Plain words, typed."},
        {"words, typed.\n\n", "words.\n\n\\color(\\linear-gradient([white,black])){New.}\n\n"},
        {"{Green words.}", "{Green\n\nwords.}"},
        {"\\color(\\linear-gradient([white,black])){New.}\n\n", ""},
        {"(r:200,g:0,b:0)", "(r:0,g:200,b:200)"}};
    return edited_as_cold(source, edits, sizeof(edits) / sizeof(*edits), NULL);
}

/* Tab stops set and cleared while editing: a paragraph wrapped in the document's first list of
 * them, one before it in another list, a plain one typed in, the second list given a leader and
 * taken away again. Each graph numbers the lists it holds in its own order, and what an edit leaves
 * keeps its own. */
static bool paragraph_tab_stops_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style:basic)\n"
        "\\paginate(t,width:5in,height:3in,margin:0.5in){First\\tab words.\n\n"
        "Plain\\tab words.\n\nLast words.}\n";
    static const char *const edits[][2] = {
        {"Plain\\tab words.", "\\block(tab-stops:[2in]){Plain\\tab words.}"},
        {"First\\tab words.", "\\block(tab-stops:[3in]){First\\tab words.}"},
        {"Last words.", "Last words, typed."},
        {"[3in]", "[(at:3.5in,align:end,leader:\".\")]"},
        {"\\block(tab-stops:[(at:3.5in,align:end,leader:\".\")]){First\\tab words.}",
         "First\\tab words."}};
    return edited_as_cold(source, edits, sizeof(edits) / sizeof(*edits), NULL);
}

/* A script taken out of the one holding it and put back, one script's two styles parted, and two
 * \\nobreak bodies made one: the text and each character's own style stay as they were, but not
 * the sizes and line breaks they are set with. */
static bool regrouped_text_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style:basic)\n"
        "\\paginate(t,width:3in,height:4in,margin:0.5in){"
        "Some words before x^{aaaaaaaa_{bbbbbbbb}} and others that follow it on the next lines.\n\n"
        "The words \\nobreak{aaaaaaaaaaaaaaaa\u2014}\\nobreak{\\strong{bbbbbbbbbbbbbbbb}} here.\n\n"
        "Last words.}\n";
    static const char *const edits[][2] = {
        {"x^{aaaaaaaa_{bbbbbbbb}}", "x^{aaaaaaaa}_{bbbbbbbb}"},
        {"x^{aaaaaaaa}_{bbbbbbbb}", "x^{aaaaaaaa_{bbbbbbbb}}"},
        {"\u2014}\\nobreak{\\strong{bbbbbbbbbbbbbbbb}}", "\u2014\\strong{bbbbbbbbbbbbbbbb}}"},
        {"\u2014\\strong{bbbbbbbbbbbbbbbb}}", "\u2014}\\nobreak{\\strong{bbbbbbbbbbbbbbbb}}"}};
    return edited_as_cold(source, edits, sizeof(edits) / sizeof(*edits), NULL);
}

#define RUST "(spot:\"Rust\",fallback:(c:0%,m:60%,y:80%,k:20%))"
#define GOLD "(spot:\"Gold\",fallback:(c:0%,m:20%,y:90%,k:0%))"
#define CLAY "(spot:\"Clay\",fallback:(c:0%,m:50%,y:50%,k:20%))"
#define INKED \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n" \
    "\\document(style:basic)\n"

/* Spot inks while editing. A document lists its inks where it reads each first, so an edit that
 * adds a record, or takes the first of an ink away, gives the others another place in that list
 * under text it does not name: in one text, where an ink's first records go once another ink stands
 * between them; in what else holds a colour, a gradient, a box's fill and line and a line under
 * text; in a second text, whose ink is the document's first when the first text's goes; and in
 * shared values, one of them given another fallback. */
static bool paragraph_inks_editing(void)
{
    static const char one[] =
        INKED "\\paginate(t,width:4in,height:3in,margin:0.5in){First words.\n\n"
              "\\color(" RUST "){Rust one.}\n\nPlain words.\n\n"
              "\\color(" RUST "){Rust two.}\n\nLast words.}\n";
    static const char *const one_edits[][2] = {{"Plain words.", "\\color(" GOLD "){Gold words.}"},
                                               {"Last words.", "\\color(" RUST "){Rust three.}"},
                                               {"\\color(" RUST "){Rust one.}", "Plain one."},
                                               {"\\color(" RUST "){Rust two.}", "Plain two."}};
    static const char *const one_inks[] = {"Rust Rust", "Rust Gold Rust", "Rust Gold Rust Rust",
                                           "Gold Rust Rust", "Gold Rust"};
    static const char held[] =
        INKED "\\paginate(t,width:4in,height:3in,margin:0.5in){First words.\n\nPlain words.\n\n"
              "\\block(fill:" CLAY ",stroke:(paint:" RUST ",width:1pt)){Boxed words.}\n\n"
              "\\color(\\linear-gradient([" RUST ",paper])){Graded words.}\n\n"
              "\\format(underline:(paint:" CLAY ",width:1pt)){Lined words.}}\n";
    static const char *const held_edits[][2] = {{"First words.", "\\color(" GOLD "){Gold words.}"},
                                                {"Plain words.", "Plain words, typed."},
                                                {"\\color(" GOLD "){Gold words.}", "First words."}};
    /* A box is filled before its page's text is painted. */
    static const char *const held_inks[] = {"Clay Clay", "Clay Gold Clay", "Clay Gold Clay",
                                            "Clay Clay"};
    static const char two[] =
        INKED "\\paginate(a,width:4in,height:3in,margin:0.5in){First words.\n\n"
              "\\color(" RUST "){Rust one.}}\n"
              "\\paginate(t,width:4in,height:3in,margin:0.5in){"
              "\\color(" GOLD "){Gold words.}\n\nLast words.}\n";
    static const char *const two_edits[][2] = {{"\\color(" RUST "){Rust one.}", "Plain one."},
                                               {"First words.", "\\color(" CLAY "){Clay words.}"},
                                               {"\\color(" GOLD "){Gold words.}", "Plain words."}};
    static const char *const two_inks[] = {"Rust Gold", "Gold", "Clay Gold", "Clay"};
    static const char shared[] =
        INKED "\\let(rust:" RUST ")\n\\let(clay:" CLAY ")\n\\let(gold:" GOLD ")\n"
              "\\paginate(a,width:4in,height:3in,margin:0.5in){First words.\n\n"
              "\\color(clay){Clay words.}\n\nLast words.}\n";
    static const char *const shared_edits[][2] = {
        {"\\let(gold:" GOLD ")\n", ""},
        {"\\let(rust:", "\\let(gold:" GOLD ")\n\\let(rust:"},
        {"\\let(rust:" RUST ")\n", ""},
        {"(c:0%,m:50%,y:50%,k:20%)", "(c:0%,m:50%,y:50%,k:30%)"}};
    static const char *const shared_inks[] = {"Clay", "Clay", "Clay", "Clay", "Clay"};
    return edited_as_cold(one, one_edits, sizeof(one_edits) / sizeof(*one_edits), one_inks) &&
           edited_as_cold(held, held_edits, sizeof(held_edits) / sizeof(*held_edits), held_inks) &&
           edited_as_cold(two, two_edits, sizeof(two_edits) / sizeof(*two_edits), two_inks) &&
           edited_as_cold(shared, shared_edits, sizeof(shared_edits) / sizeof(*shared_edits),
                          shared_inks);
}

/* Two paragraphs in one spot ink, `ink` its record, and an edit that gives the first's record `to`
 * for its `from`, as long: another ink the document cannot hold beside the second's, whose record,
 * which the edit does not name, is a problem then; and an edit that takes that back, which clears
 * it. Each as a cold open of the same bytes. */
static bool disputed_as_cold(const char *ink, const char *from, const char *to)
{
    char source[1024];
    CHECK(snprintf(source, sizeof(source),
                   INKED "\\paginate(t,width:4in,height:3in,margin:0.5in){First words.\n\n"
                         "\\color(%s){One.}\n\nPlain words.\n\n\\color(%s){Two.}\n\nLast words.}\n",
                   ink, ink) < (int)sizeof(source));
    const size_t first = (size_t)(strstr(source, ink) - source);
    const size_t second = (size_t)(strstr(source + first + 1, ink) - source);
    const size_t at = (size_t)(strstr(source, from) - source);
    const size_t length = strlen(from);
    CHECK(strlen(to) == length && at > first && at < second);
    const litryn_live_native_policy saved = session_native;
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        session_native = saved;
        if (mode)
        {
            session_native = worker_policy(mode == 2);
        }
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2260 + mode,
                                                      &policy, source, strlen(source), NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        for (size_t k = 0; k < 2; ++k)
        {
            const litryn_editor_source_change change = {at, at + length, k ? from : to, length};
            const litryn_editor_command c = {.sequence = k + 1,
                                             .revision = litryn_editor_session_state(s).revision,
                                             .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                             .changes = &change,
                                             .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            CHECK(equals_cold(s, &report));
            litryn_editor_problem listed[4];
            CHECK(litryn_editor_session_problems_from(s, 0, listed, 4) == (k ? 0 : 1));
            /* A value of another kind or out of range, at the second. */
            CHECK(k || (listed[0].code == 3035 && listed[0].from == second));
        }
        CHECK(pdf_equals_cold(s, &report, &policy));
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* A second fallback of a spot ink's name, and a second name of its digest (tests/test_page_tree.c),
 * each written into the first of two paragraphs in it. */
static bool disputed_inks_editing(void)
{
    return disputed_as_cold(GOLD, "m:20%", "m:30%") &&
           disputed_as_cold("(spot:\"wcnaiwp6ls4bh\",fallback:(c:9%,m:0%,y:0%,k:0%))",
                            "wcnaiwp6ls4bh", "4ue2nhz6xasnf");
}

#undef INKED
#undef CLAY
#undef GOLD
#undef RUST

/* Effects from every source a group paints under edits: a group's own mask, a use of an
 * artwork with a glow of its own inside a shadow, and stroked text inside a glow; Source edits
 * widen the text's stroke, change the inner glow's blur, drop the mask and type in the text. Each
 * proof is byte-identical to a cold open of the same bytes, with plans and pages reused and
 * verified and without reuse, and each edit changes it. */
static bool effect_sources_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style:basic)\n"
        "\\artwork(m){\\ellipse(x:0in,y:0in,width:1in,height:0.5in,fill:black)}\n"
        "\\artwork(sq){\\group(glow:(paint:black,blur:1mm)){"
        "\\rectangle(x:0in,y:0in,width:0.5in,height:0.5in,fill:black)}}\n"
        "\\story(s,through:[f]){\\format(text-stroke:(paint:black,width:1pt)){Stroked words.}}\n"
        "\\page(p,width:4in,height:3in){\n"
        "\\group(x:0.5in,y:0.5in,shadow:black,mask:m){"
        "\\rectangle(x:0in,y:0in,width:1in,height:0.5in,fill:black)}\n"
        "\\group(x:2in,y:0.5in,shadow:black){\\sq}\n"
        "\\group(x:0.5in,y:1.5in,glow:(paint:black,blur:1.5mm)){"
        "\\frame(f,x:0in,y:0in,width:3in,height:0.6in)}}\n";
    static const char *const edits[][2] = {{"width:1pt", "width:2pt"},
                                           {"blur:1mm", "blur:2mm"},
                                           {",mask:m", ""},
                                           {"words.", "words, typed."}};
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2240 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[5] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[0]) == LITRYN_OK);
        for (size_t k = 0; k < 4; ++k)
        {
            CHECK(table_source_edit(s, edits[k][0], edits[k][1], k + 1, &report));
            CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024, false,
                                              &proofs[k + 1]) == LITRYN_OK);
            CHECK(proofs[k].length != proofs[k + 1].length ||
                  memcmp(proofs[k].data, proofs[k + 1].data, proofs[k + 1].length));
        }
        for (size_t i = 0; i < 5; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* Glyphs under a glow are kept by their identity (the effect
 * cache keys a glyph by its font set's namespace, face and glyph): text typed in another frame
 * keeps the glow's pixels, other font bytes under the declared file (Tinos Bold for Regular: the
 * same face and glyph numbers) give other pixels, and the first bytes back the first again, each
 * proof byte-identical to a cold open of the same bytes, with plans and pages reused and kept
 * effects rasterized cold again and compared, and without reuse. */
static bool glyph_keyed_effects_editing(void)
{
    static const char source[] = "\\font(\"Tinos\",file:\"fonts/tinos.ttf\")\n"
                                 "\\style(basic,font-family:\"Tinos\",font-size:14pt)\n"
                                 "\\document(style:basic)\n"
                                 "\\story(s,through:[f]){Glowing words.}\n"
                                 "\\story(t,through:[g]){Plain words.}\n"
                                 "\\page(p,width:4in,height:3in){\n"
                                 "\\group(x:0.5in,y:0.5in,glow:(paint:black,blur:1mm)){"
                                 "\\frame(f,x:0in,y:0in,width:3in,height:0.6in)}\n"
                                 "\\frame(g,x:0.5in,y:2in,width:3in,height:0.5in)}\n";
    static const char drawing[] = "<svg xmlns=\"http://www.w3.org/2000/svg\"/>";
    litryn_vector regular, bold;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/tinos/Tinos-Regular.ttf", &regular));
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/tinos/Tinos-Bold.ttf", &bold));
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2256 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(s, "fonts/tinos.ttf", regular.data,
                                                   regular.length) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[4] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[0]) == LITRYN_OK);
        {
            /* Typed in the plain frame (the cold session below holds the declared file). */
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(s, &length);
            const char *found = strstr(bytes, "Plain words.");
            CHECK(found);
            const size_t at = (size_t)(found - bytes) + strlen("Plain words");
            const litryn_editor_source_change change = {at, at, ", typed", strlen(", typed")};
            const litryn_editor_command edit = {.sequence = 1,
                                                .revision = litryn_editor_session_state(s).revision,
                                                .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                                .changes = &change,
                                                .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        }
        CHECK(svg_text_equals_cold(s, &report, &policy, &regular, drawing));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[1]) == LITRYN_OK);
        const litryn_vector *fonts[2] = {&bold, &regular};
        for (size_t k = 0; k < 2; ++k)
        {
            CHECK(litryn_editor_session_library_supply(s, "fonts/tinos.ttf", fonts[k]->data,
                                                       fonts[k]->length) == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            CHECK(svg_text_equals_cold(s, &report, &policy, fonts[k], drawing));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024, false,
                                              &proofs[k + 2]) == LITRYN_OK);
        }
        /* Bold glows otherwise; Regular back glows as before. */
        CHECK(proofs[1].length != proofs[2].length ||
              memcmp(proofs[1].data, proofs[2].data, proofs[1].length));
        CHECK(proofs[1].length == proofs[3].length &&
              !memcmp(proofs[1].data, proofs[3].data, proofs[1].length));
        for (size_t i = 0; i < 4; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    litryn_vector_destroy(&regular);
    litryn_vector_destroy(&bold);
    return true;
}

/* No count of effect pixels in a session: a tight shadow
 * under a card as large as the page, 4.2 million pixels at the finest step, composes; its blur and
 * its card's size edited, each proof byte-identical to a cold open of the same bytes, with plans
 * and pages reused and verified and without reuse, and each edit changing it. */
static bool large_effect_editing(void)
{
    static const char source[] =
        "\\page(p,width:6in,height:8in){\\group(x:0.1in,y:0.1in,shadow:(blur:0.3mm)){"
        "\\rectangle(x:0in,y:0in,width:5.8in,height:7.8in,fill:(r:250,g:246,b:236))}}\n";
    static const char *const edits[][2] = {{"blur:0.3mm", "blur:0.4mm"},
                                           {"width:5.8in", "width:5.7in"}};
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2242 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[3] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          128 * 1024 * 1024, false, &proofs[0]) == LITRYN_OK);
        for (size_t k = 0; k < 2; ++k)
        {
            CHECK(table_source_edit(s, edits[k][0], edits[k][1], k + 1, &report));
            CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 128 * 1024 * 1024, false,
                                              &proofs[k + 1]) == LITRYN_OK);
            CHECK(proofs[k].length != proofs[k + 1].length ||
                  memcmp(proofs[k].data, proofs[k + 1].data, proofs[k + 1].length));
        }
        for (size_t i = 0; i < 3; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* Gradients on lines: gradient text's underline, a plain
 * word's underline in a gradient of its own, a box's edge, a `\let` line and a table's rules, under
 * edits that move the gradient to the text's strike, give an edge a colour, change the named
 * line's gradient, type in the text, widen the frame without reflowing it (each gradient's span
 * alone changes) and add a table row (the earlier rules' span grows). Each proof is
 * byte-identical to a cold open of the same bytes, with plans and pages reused and verified and
 * without reuse, and each edit changes it. */
static bool gradient_lines_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style:basic)\n"
        "\\let(dusk:\\linear-gradient([(r:255,g:150,b:60),(r:150,g:70,b:230)]),"
        "rim:(paint:\\linear-gradient([(r:20,g:60,b:120),(r:180,g:80,b:40)]),width:2pt))\n"
        "\\style(glow,color:dusk,underline:true)\n"
        "\\story(s,through:[f]){\\format(glow){Sunset over the harbour.} "
        "\\format(underline:(paint:dusk)){plain}\n\n"
        "\\table(row-rule:rim,column-rule:rim){\\row{A | B}\\row{C | D}}}\n"
        "\\page(p,width:4in,height:3in){\n"
        "\\frame(f,x:0.5in,y:0.5in,width:3in,height:1.5in,stroke:(top:dusk,left:rim))}\n";
    static const char *const edits[][2] = {
        {"underline:true", "strike:true"},
        {"top:dusk", "top:(r:20,g:60,b:120)"},
        {"(r:180,g:80,b:40)]),width", "(r:40,g:160,b:90)]),width"},
        {"harbour.", "harbour, typed."},
        {"width:3in", "width:3.5in"},
        {"\\row{C | D}}", "\\row{C | D}\\row{E | F}}"}};
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2244 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[7] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[0]) == LITRYN_OK);
        for (size_t k = 0; k < 6; ++k)
        {
            CHECK(table_source_edit(s, edits[k][0], edits[k][1], k + 1, &report));
            CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024, false,
                                              &proofs[k + 1]) == LITRYN_OK);
            CHECK(proofs[k].length != proofs[k + 1].length ||
                  memcmp(proofs[k].data, proofs[k + 1].data, proofs[k + 1].length));
        }
        for (size_t i = 0; i < 7; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* A drawn shape's whole stroke from the shape inspector (box edit field 1 on its `#N`) and
 * Duplicate's copy of a shape's own bytes (the tree's copy), each proof byte-identical to a cold
 * open of the same bytes, with plans and pages reused and verified and without reuse, and each
 * edit changing it. */
static bool shape_stroke_and_copy_editing(void)
{
    static const char source[] =
        "\\page(p,width:4in,height:3in){\n"
        "  \\rectangle(x:0.5in,y:0.5in,width:1in,height:1in,fill:(r:200,g:180,b:120),corner:6pt)\n"
        "  \\ellipse(x:2in,y:0.5in,width:1in,height:1in,fill:(r:180,g:80,b:40))\n"
        "}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2215 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[4] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[0]) == LITRYN_OK);
        static const char *const shapes[2] = {"#0", "#1"};
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_editor_command c = {.sequence = k + 1,
                                       .revision = litryn_editor_session_state(s).revision};
            const char *subject = "#0";
            litryn_publishing_tree_request copy = {
                .action = LITRYN_PUBLISHING_TREE_COPY,
                .ids = &subject,
                .count = 1,
                .dx = {.absolute = {1, 4, false}, .em = {0, 1, false}},
                .dy = {.absolute = {1, 4, false}, .em = {0, 1, false}}};
            if (k < 2)
            {
                c.kind = LITRYN_EDITOR_BOX_EDIT;
                c.furniture_field = 1;
                c.text = "black";
                c.length = 5;
                c.style = shapes[k];
            }
            else
            {
                c.kind = LITRYN_EDITOR_PAGE_TREE;
                c.tree = &copy;
            }
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024, false,
                                              &proofs[k + 1]) == LITRYN_OK);
        }
        CHECK(session_holds(s, "  \\rectangle(stroke:black,x:0.5in,y:0.5in,width:1in,height:1in,"
                               "fill:(r:200,g:180,b:120),corner:6pt)\n"
                               "  \\rectangle(stroke:black,x:0.75in,y:0.75in,width:1in,"
                               "height:1in,fill:(r:200,g:180,b:120),corner:6pt)\n"
                               "  \\ellipse(stroke:black,x:2in,"));
        for (size_t i = 0; i < 3; ++i)
        {
            CHECK(proofs[i].length != proofs[i + 1].length ||
                  memcmp(proofs[i].data, proofs[i + 1].data, proofs[i + 1].length));
        }
        for (size_t i = 0; i < 4; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* Edges on rounded boxes (LANGUAGE §5, §12) under edits: the frame inspector adds a frame's
 * left edge beside its rounded corners and sets a ruled rectangle's corner (box edit fields 7 and
 * 3), Source edits give the frame a corner record and align the rectangle's edge inside; each proof
 * is byte-identical to a cold open of the same bytes, with plans and pages reused and verified and
 * without reuse, and each edit changes it. */
static bool rounded_edges_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:4in,height:3in){\n"
        "  \\rectangle(x:0.5in,y:0.5in,width:1.5in,height:1in,fill:(r:200,g:180,b:120),"
        "corner:12pt,stroke:(top:(paint:(r:180,g:80,b:40),width:3pt)))\n"
        "  \\frame(f,x:2.2in,y:0.5in,width:1.5in,height:1in,inset:6pt,corner:6pt,"
        "stroke:(top:black,bottom:black)){Ruled words.}\n"
        "}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2217 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[5] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[0]) == LITRYN_OK);

        static const struct
        {
            const char *box, *value, *holds;
            unsigned field;
        } edits[2] = {{"f", "black", "stroke:(top:black,bottom:black,left:black)", 7},
                      {"#0", "4", "corner:4pt", 3}};

        for (size_t k = 0; k < 2; ++k)
        {
            litryn_editor_command c = {.sequence = k + 1,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_BOX_EDIT,
                                       .furniture_field = edits[k].field,
                                       .text = edits[k].value,
                                       .length = strlen(edits[k].value)};
            c.style = edits[k].box;
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(session_holds(s, edits[k].holds));
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024, false,
                                              &proofs[k + 1]) == LITRYN_OK);
        }
        CHECK(table_source_edit(s, "corner:6pt", "corner:(top-left:6pt,bottom-right:20pt)", 3,
                                &report));
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[3]) == LITRYN_OK);
        CHECK(table_source_edit(s, "width:3pt)", "width:3pt,position:inside)", 4, &report));
        CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[4]) == LITRYN_OK);
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(proofs[i].length != proofs[i + 1].length ||
                  memcmp(proofs[i].data, proofs[i + 1].data, proofs[i + 1].length));
        }
        for (size_t i = 0; i < 5; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* One corner at a time and a frame's paint through its object style (LANGUAGE §5, §6) under
 * edits: a rectangle's one radius becomes the record of its four corners with one changed (box
 * edit field 34), a frame's corner record loses a corner (33), a frame's stroke width and its top
 * left corner, which it takes from its style, are written on it as the part changed alone, which
 * merges with the style's (2, 33), and the style's own box changes one corner (38). Each proof is
 * byte-identical to a cold open of the same bytes, with plans and pages reused and verified and
 * without reuse, and each edit changes it. */
static bool corner_and_styled_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style:basic)\n"
        "\\style(boxed,fill:(r:236,g:242,b:250),stroke:(paint:(r:40,g:70,b:120),width:1pt),"
        "corner:8pt)\n"
        "\\page(p,width:4in,height:3in){\n"
        "  \\rectangle(x:0.5in,y:0.5in,width:1.5in,height:1in,fill:(r:200,g:180,b:120),"
        "corner:12pt)\n"
        "  \\frame(f,x:2.2in,y:0.5in,width:1.5in,height:1in,inset:6pt,"
        "corner:(top-left:6pt,bottom-right:6pt),fill:(r:240,g:230,b:210)){Cornered words.}\n"
        "  \\rectangle(x:0.5in,y:1.8in,width:1.5in,height:1in,style:boxed)\n"
        "  \\frame(g,x:2.2in,y:1.8in,width:1.5in,height:1in,inset:6pt,style:boxed){Styled.}\n"
        "}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2222 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[6] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[0]) == LITRYN_OK);

        static const struct
        {
            const char *box, *value, *holds;
            unsigned field;
        } edits[5] = {{"#0", "3",
                       "corner:(top-left:12pt,top-right:3pt,bottom-right:12pt,bottom-left:12pt))",
                       34},
                      /* Empty takes a corner the box writes away. */
                      {"f", "", "corner:(bottom-right:6pt),fill", 33},
                      {"g", "2", "\\frame(g,stroke:(width:2pt),x:2.2in", 2},
                      {"g", "16", "\\frame(g,corner:(top-left:16pt),stroke:", 33},
                      {"boxed", "",
                       "width:1pt),corner:(top-left:8pt,bottom-right:8pt,bottom-left:8pt))\n", 38}};

        for (size_t k = 0; k < 5; ++k)
        {
            litryn_editor_command c = {.sequence = k + 1,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_BOX_EDIT,
                                       .furniture_field = edits[k].field,
                                       .text = edits[k].value,
                                       .length = strlen(edits[k].value)};
            c.style = edits[k].box;
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            if (!session_holds(s, edits[k].holds))
            {
                fprintf(stderr, "corner edit %zu does not hold %s\n", k, edits[k].holds);
                return false;
            }
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024, false,
                                              &proofs[k + 1]) == LITRYN_OK);
        }
        for (size_t i = 0; i < 5; ++i)
        {
            CHECK(proofs[i].length != proofs[i + 1].length ||
                  memcmp(proofs[i].data, proofs[i + 1].data, proofs[i + 1].length));
        }
        for (size_t i = 0; i < 6; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* Records named with \\let on paragraph and table boxes (LANGUAGE §3) under edits to the
 * \\let alone (beside a record naming itself and records naming others twice): a corner record's
 * radius (paint only), an inset record's side (the lines narrow), a line an edge record names (two
 * names away) and the edge record itself. Each proof is byte-identical to a cold open of the same
 * bytes without reuse, and as the editor worker runs it with plans, sections and pages reused, then
 * each reuse verified; each edit changes it. A section keyed without the record's bytes would be
 * reused stale. */
static bool named_paragraph_box_editing(void)
{
    static const char source[] =
        "\\let(ink:(r:30,g:60,b:90),fine-rule:(paint:ink,width:0.5pt),soft:(top-left:6pt),"
        "ruled:(top:fine-rule,bottom:(paint:ink,width:2pt)),pad:(left:6pt,right:6pt),"
        /* A record naming itself, and one naming another twice through a third: each is keyed
         * once (the heading's id reads `deep`). */
        "self:(x:self),twice:(p:soft,q:soft),deep:(p:twice,q:twice,r:self))\n"
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\style(callout,fill:(r:222,g:203,b:164),corner:soft,stroke:ruled,inset:pad)\n"
        "\\document(style:basic)\n"
        "\\paginate(t,width:4in,height:3in,margin:0.5in){\\heading(deep){Named}\n\n"
        "\\block(callout){A callout long enough "
        "to wrap onto a second line in its narrowed measure.}\n\n"
        "\\table(stroke:ruled,corner:soft,column-widths:[1fr,1fr]){\n"
        "\\row{A | \\cell(stroke:ruled){B}}\n}}\n";
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        litryn_live_policy policy = session_policy();
        if (mode)
        {
            worker.publication_reuse =
                mode == 1 ? LITRYN_PUBLICATION_REUSE_ON : LITRYN_PUBLICATION_REUSE_VERIFY;
            policy.native = &worker;
        }
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2219 + mode,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[5] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[0]) == LITRYN_OK);
        static const char *const edits[4][2] = {
            {"soft:(top-left:6pt)", "soft:(top-left:12pt)"},
            {"pad:(left:6pt,", "pad:(left:24pt,"},
            {"fine-rule:(paint:ink,width:0.5pt)", "fine-rule:(paint:ink,width:3pt)"},
            {"ruled:(top:fine-rule,bottom:(paint:ink,width:2pt))", "ruled:(top:fine-rule)"}};
        for (size_t k = 0; k < 4; ++k)
        {
            CHECK(table_source_edit(s, edits[k][0], edits[k][1], k + 1, &report));
            CHECK(pdf_equals_cold(s, &report, &policy) && equals_cold(s, &report));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024, false,
                                              &proofs[k + 1]) == LITRYN_OK);
        }
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(proofs[i].length != proofs[i + 1].length ||
                  memcmp(proofs[i].data, proofs[i + 1].data, proofs[i + 1].length));
        }
        for (size_t i = 0; i < 5; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    puts("PASS named box records: a \\let corner, inset and edge record (and a line it names) "
         "edited, equal to cold with sections and pages reused and verified");
    return true;
}

/* Text `overprint` (LANGUAGE §5) under edits: Styles' property command sets a style's
 * overprint, a Source edit replaces it and removes it; each proof is byte-identical to a cold
 * open of the same bytes, with plans and pages reused and verified and without reuse, and each
 * edit changes the proof (the preview shows no overprint, so only the PDF tells them apart). */
static bool text_overprint_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\style(lead,color:(c:0%,m:100%,y:0%,k:0%))\n"
        "\\document(style:basic)\n"
        "\\paginate(t,width:4in,height:3in,margin:0.5in){\\block(lead){Magenta words.}\n\n"
        "Black words.}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2201 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[4] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[0]) == LITRYN_OK);
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_STYLE_PROPERTY,
                                   .property = {.field = LITRYN_PRESENTATION_OVERPRINT,
                                                .text = (const unsigned char *)"fill",
                                                .length = 4}};
        c.style = "lead";
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(session_holds(s, "\\style(lead,overprint:fill,color:(c:0%,m:100%,y:0%,k:0%))"));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(pdf_equals_cold(s, &report, &policy));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[1]) == LITRYN_OK);
        CHECK(table_source_edit(s, "overprint:fill", "overprint:none", 2, &report));
        CHECK(pdf_equals_cold(s, &report, &policy));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[2]) == LITRYN_OK);
        CHECK(table_source_edit(s, "overprint:none,", "", 3, &report));
        CHECK(pdf_equals_cold(s, &report, &policy));
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[3]) == LITRYN_OK);
        /* Overprinting its own proof (none knocks magenta out as unset does); removed, the first
         * again. */
        for (size_t i = 0; i < 3; i += 2)
        {
            CHECK(proofs[i].length != proofs[1].length ||
                  memcmp(proofs[i].data, proofs[1].data, proofs[1].length));
        }
        CHECK(proofs[3].length == proofs[0].length &&
              !memcmp(proofs[3].data, proofs[0].data, proofs[0].length));
        for (size_t i = 0; i < 4; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* A gradient stroke edited in Source (LANGUAGE §5), equal to a cold compile with reuse off and
 * with reuse and verification: a line's colour becomes a gradient, the gradient only it reads
 * turns, and the colour returns to the first proof. */
static bool gradient_stroke_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style:basic)\n"
        "\\let(sky:\\linear-gradient([(r:255,g:0,b:0),(r:0,g:0,b:255)],angle:0deg))\n"
        "\\paginate(t,width:4in,height:3in,margin:0.5in){Words.}\n"
        "\\page(p,width:4in,height:3in){\n"
        "  \\line(x:0.5in,y:2in,to:(x:3in,y:0in),stroke:(paint:black,width:6pt,end:arrow))\n"
        "  \\ellipse(x:2in,y:0.5in,width:1in,height:1in,stroke:(paint:black,width:4pt))\n"
        "}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2203 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[5] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[0]) == LITRYN_OK);
        static const char *const edits[][2] = {{"paint:black,width:6pt", "paint:sky,width:6pt"},
                                               {"paint:black,width:4pt", "paint:sky,width:4pt"},
                                               {"angle:0deg", "angle:90deg"},
                                               {"(paint:sky,width:6pt", "(paint:black,width:6pt"}};
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(table_source_edit(s, edits[i][0], edits[i][1], 2 + i, &report));
            CHECK(pdf_equals_cold(s, &report, &policy));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024, false,
                                              &proofs[1 + i]) == LITRYN_OK);
        }
        /* Each its own proof: the stroke's gradient and its turn reach the PDF. */
        for (size_t i = 0; i < 5; ++i)
        {
            for (size_t j = i + 1; j < 5; ++j)
            {
                CHECK(proofs[i].length != proofs[j].length ||
                      memcmp(proofs[i].data, proofs[j].data, proofs[i].length));
            }
        }
        for (size_t i = 0; i < 5; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* Corner and edge records named with \let (LANGUAGE §3, §5), edited where they are declared,
 * equal to a cold compile with reuse off and with reuse and verification. */
static bool named_box_records_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style:basic)\n"
        "\\let(tab:(top-left:4pt),rules:(top:black,bottom:black))\n"
        "\\paginate(t,width:4in,height:3in,margin:0.5in){Words.}\n"
        "\\page(p,width:4in,height:3in){\n"
        "  \\rectangle(x:0.5in,y:0.5in,width:1in,height:1in,fill:black,corner:tab)\n"
        "  \\frame(f,x:2in,y:0.5in,width:1in,height:1in,stroke:rules){Ruled.}\n"
        "}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2205 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[4] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[0]) == LITRYN_OK);
        static const char *const edits[][2] = {{"top-left:4pt", "top-left:12pt"},
                                               {"bottom:black", "bottom:(r:200,g:0,b:0)"},
                                               {"(top:black,", "(left:black,top:black,"}};
        for (size_t i = 0; i < 3; ++i)
        {
            CHECK(table_source_edit(s, edits[i][0], edits[i][1], 2 + i, &report));
            CHECK(pdf_equals_cold(s, &report, &policy));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024, false,
                                              &proofs[1 + i]) == LITRYN_OK);
        }
        for (size_t i = 0; i < 4; ++i)
        {
            for (size_t j = i + 1; j < 4; ++j)
            {
                CHECK(proofs[i].length != proofs[j].length ||
                      memcmp(proofs[i].data, proofs[j].data, proofs[i].length));
            }
        }
        for (size_t i = 0; i < 4; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* A group's arrangement (LANGUAGE §5) edited in Source: its kind, its gap, a grid's count and
 * content-align, each equal to a cold compile with reuse off and with reuse and verification. */
static bool arrange_editing(void)
{
    static const char source[] = "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
                                 "\\document(style:basic)\n"
                                 "\\paginate(t,width:4in,height:3in,margin:0.5in){Words.}\n"
                                 "\\page(p,width:4in,height:3in){\n"
                                 "  \\group(x:0.5in,y:0.5in,arrange:row,gap:2mm){\n"
                                 "    \\rectangle(width:1in,height:0.5in,fill:black)\n"
                                 "    \\ellipse(width:0.5in,height:1in,fill:black)\n"
                                 "    \\frame(f,x:0in,y:0in,width:1in,height:0.75in){Arranged.}\n"
                                 "  }\n"
                                 "}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2207 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[5] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[0]) == LITRYN_OK);
        static const char *const edits[][2] = {{"arrange:row", "arrange:column"},
                                               {"gap:2mm", "gap:6mm"},
                                               {"arrange:column", "arrange:grid,columns:2"},
                                               {"columns:2", "columns:2,content-align:top-left"}};
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(table_source_edit(s, edits[i][0], edits[i][1], 2 + i, &report));
            CHECK(pdf_equals_cold(s, &report, &policy));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024, false,
                                              &proofs[1 + i]) == LITRYN_OK);
        }
        for (size_t i = 0; i < 5; ++i)
        {
            for (size_t j = i + 1; j < 5; ++j)
            {
                CHECK(proofs[i].length != proofs[j].length ||
                      memcmp(proofs[i].data, proofs[j].data, proofs[i].length));
            }
        }
        for (size_t i = 0; i < 5; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

/* `clip: outline` edited in Source: none to outline, a child's move reshaping the outline,
 * outline to bounds and back; each publication equal to cold, with reuse off and on. */
static bool clip_outline_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style:basic)\n"
        "\\paginate(t,width:4in,height:3in,margin:0.5in){Words.}\n"
        "\\page(p,width:4in,height:3in){\n"
        "  \\group(x:0.5in,y:0.5in,width:2in,height:1in,fit:contain){\n"
        "    \\ellipse(x:0in,y:0in,width:1in,height:1in,fill:black)\n"
        "    \\rectangle(x:0.75in,y:0.25in,width:1in,height:0.5in,fill:white)\n"
        "    \\rectangle(x:-1in,y:0.4in,width:4in,height:0.2in,fill:(r:200,g:0,b:0))\n"
        "  }\n"
        "}\n";
    const litryn_live_native_policy saved = session_native;
    for (unsigned reuse = 0; reuse < 2; ++reuse)
    {
        session_native = saved;
        session_native.reuse_plans = reuse;
        session_native.verify_pages = reuse;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2209 + reuse,
                                                      &policy, source, sizeof(source) - 1, NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_vector proofs[5] = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                          64 * 1024 * 1024, false, &proofs[0]) == LITRYN_OK);
        static const char *const edits[][2] = {{"fit:contain", "fit:contain,clip:outline"},
                                               {"x:0.75in", "x:0.5in"},
                                               {"clip:outline", "clip:bounds"},
                                               {"clip:bounds", "clip:outline"}};
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(table_source_edit(s, edits[i][0], edits[i][1], 2 + i, &report));
            CHECK(pdf_equals_cold(s, &report, &policy));
            CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true,
                                              SIZE_MAX, 64 * 1024 * 1024, false,
                                              &proofs[1 + i]) == LITRYN_OK);
        }
        /* Each edit changes the page. */
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(proofs[i].length != proofs[i + 1].length ||
                  memcmp(proofs[i].data, proofs[i + 1].data, proofs[i].length));
        }
        for (size_t i = 0; i < 5; ++i)
        {
            litryn_vector_destroy(&proofs[i]);
        }
        litryn_editor_session_destroy(s);
    }
    session_native = saved;
    return true;
}

static bool session_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(catalogue_family_on_first_use());
    SESSION_CASE(font_questions_follow_edits());
    SESSION_CASE(missing_fonts_follow_edits());
    SESSION_CASE(problems_out_of_memory());
    return passed;
}

/* A style's text values of any length (DEVELOPMENT "No artificial limits"): a `font-family` list
 * of 509 bytes naming declared families with quotes in them, written whole into a named style and
 * into the document's however it is written, and a `features:` list of 99 features, each
 * composing in one Undo step. */
static bool long_style_values(void)
{
    /* Five families a font file declares, four named in 125 bytes with quotes in them: 509 bytes
     * listed. */
    static char families[700], written[1400], declared[1400], features[1024];
    size_t listed = (size_t)snprintf(families, sizeof(families), "Tinos");
    size_t spelled = (size_t)snprintf(written, sizeof(written), "[\"Tinos\"");
    size_t fonts = (size_t)snprintf(declared, sizeof(declared),
                                    "\\font(\"Tinos\", file: \"fonts/serif.ttf\")\n");
    for (unsigned k = 0; k < 4; ++k)
    {
        char tail[106]; /* 105 bytes after `A "quoted" family k `: 125 in all. */
        memset(tail, 'f', sizeof(tail) - 1);
        tail[sizeof(tail) - 1] = 0;
        listed += (size_t)snprintf(families + listed, sizeof(families) - listed,
                                   "\x1f"
                                   "A \"quoted\" family %u %s",
                                   k, tail);
        spelled += (size_t)snprintf(written + spelled, sizeof(written) - spelled,
                                    ", \"A \\\"quoted\\\" family %u %s\"", k, tail);
        fonts += (size_t)snprintf(declared + fonts, sizeof(declared) - fonts,
                                  "\\font(\"A \\\"quoted\\\" family %u %s\", file: "
                                  "\"fonts/serif.ttf\")\n",
                                  k, tail);
    }
    snprintf(written + spelled, sizeof(written) - spelled, "]");
    CHECK(listed > 500 && listed < sizeof(families) && fonts < sizeof(declared));
    size_t used = (size_t)snprintf(features, sizeof(features), "[");
    for (unsigned k = 1; k <= 99; ++k)
    {
        used += (size_t)snprintf(features + used, sizeof(features) - used, "%s\"cv%02u\"",
                                 k > 1 ? ", " : "", k);
    }
    snprintf(features + used, sizeof(features) - used, "]");
    static const char *const bodies[4] = {
        "\\style(lead)\n\\paginate(s){\\block(lead){A paragraph of text.}}\n",
        "\\document(size: a5)\n\\paginate(s){A paragraph of text.}\n",
        "\\document\n\\paginate(s){A paragraph of text.}\n",
        "\\paginate(s){A paragraph of text.}\n"};
    litryn_vector font;
    CHECK(
        read_fixture(LITRYN_TEST_ROOT "/tests/fonts/source-serif/SourceSerif4-Regular.otf", &font));
    for (unsigned k = 0; k < 4; ++k)
    {
        static char source[2048];
        snprintf(source, sizeof(source), "%s%s", declared, bodies[k]);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1960 + k,
                                                      &policy, source, strlen(source), NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(session, "fonts/serif.ttf", font.data,
                                                   font.length) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        for (unsigned v = 0; v < 2; ++v)
        {
            const char *const text = v ? features : families;
            litryn_editor_command c = {
                .sequence = 2 * v + 1,
                .revision = litryn_editor_session_state(session).revision,
                .kind = LITRYN_EDITOR_STYLE_PROPERTY,
                .property = {.field = v ? LITRYN_PRESENTATION_FEATURES : LITRYN_PRESENTATION_FAMILY,
                             .text = (const unsigned char *)text,
                             .length = strlen(text)}};
            c.style = k ? LITRYN_PUBLISHING_DOCUMENT_STYLE : "lead";
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(session_holds(session, v ? features : written));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK);
            const litryn_editor_command undo = {.sequence = 2 * v + 2,
                                                .revision =
                                                    litryn_editor_session_state(session).revision,
                                                .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(bytes_are(session, source));
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    litryn_vector_destroy(&font);
    return true;
}

/* The facts a cold session of s's bytes gives, with the font file supplied, which s's must equal.
 */
static bool facts_equal_cold(litryn_editor_session *s, const litryn_live_report *warm_report,
                             const litryn_vector *font)
{
    size_t length = 0;
    const unsigned char *source = litryn_editor_session_bytes(s, &length);
    litryn_live_policy policy = session_policy();
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 9, &policy,
                                                  (const char *)source, length, NULL, 0, NULL,
                                                  &cold) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(cold, "fonts/serif.otf", font->data, font->length) ==
          LITRYN_OK);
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
    return same;
}

/* A \font's family of any length (DEVELOPMENT "No artificial limits"), here 300 bytes: held
 * whole by the graph, its face setting the text that names it, cold and after typing, with plans
 * kept or not; and a face added from a file at a 300-byte path is declared whole in one edit. */
static bool long_font_family(void)
{
    static char family[301], source[1024], path[301], added[700];
    size_t length = 0;
    for (unsigned k = 0; length < 290; ++k)
    {
        length += (size_t)snprintf(family + length, sizeof(family) - length, "%sHarbour %02u",
                                   k ? " " : "", k);
    }
    memset(family + length, 'z', 300 - length);
    family[300] = 0;
    snprintf(source, sizeof(source),
             "\\font(\"%s\", file: \"fonts/serif.otf\")\n\\style(body, font-family: \"%s\")\n"
             "\\paginate(s, width: 2.5in, height: 6in, margin: 0.25in){\\block(body){The pilots "
             "read the channel.}}\n",
             family, family);
    memcpy(path, "fonts/", 6);
    memset(path + 6, 'p', 290);
    memcpy(path + 296, ".otf", 5);
    snprintf(added, sizeof(added), "\\font(\"Source Serif 4\", file: \"%s\")", path);
    litryn_vector font;
    CHECK(
        read_fixture(LITRYN_TEST_ROOT "/tests/fonts/source-serif/SourceSerif4-Regular.otf", &font));
    for (unsigned run = 0; run < 2; ++run)
    {
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        native.reuse_plans = run == 0;
        native.verify_pages = run == 0;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2311 + run,
                                                      &policy, source, strlen(source), NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(session, "fonts/serif.otf", font.data,
                                                   font.length) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_publishing_report graph = {0};
        litryn_publishing_view view;
        CHECK(litryn_editor_session_publishing(session, report.revision, &graph) == LITRYN_OK &&
              graph.result && litryn_publishing_get(graph.result, &view) == LITRYN_OK);
        CHECK(view.font_count == 1 && view.fonts[0].family_length == 300 &&
              !strcmp(view.fonts[0].family, family) &&
              view.fonts[0].stand_in == LITRYN_PUBLISHING_HINT_NONE);
        litryn_publishing_report_destroy(&graph);
        /* The declared face sets the text: its file lists the instance in use. */
        litryn_vector json = {0};
        CHECK(litryn_editor_session_library_state(session, report.revision, true, 1024 * 1024,
                                                  &json) == LITRYN_OK &&
              litryn_vector_append(&json, "", 1) == LITRYN_OK);
        CHECK(strstr(json.data, "\"instances\":[[") != NULL);
        litryn_vector_destroy(&json);
        CHECK(facts_equal_cold(session, &report, &font));
        litryn_live_edit_target caret;
        CHECK(caret_at(session, 5, &caret));
        litryn_editor_command e = {.sequence = 1,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = caret,
                                   .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                   .text = "x",
                                   .length = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &e, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(session_holds(session, "The pxilots") && facts_equal_cold(session, &report, &font));
        /* A face added from a file at a long path: its line whole. */
        CHECK(litryn_editor_session_library_supply(session, path, font.data, font.length) ==
              LITRYN_OK);
        litryn_editor_command add = {.sequence = 2,
                                     .revision = litryn_editor_session_state(session).revision,
                                     .kind = LITRYN_EDITOR_FONT_ADD,
                                     .text = path,
                                     .length = strlen(path) + 1};
        CHECK(litryn_editor_session_execute(session, &add, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(session_holds(session, added));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    litryn_vector_destroy(&font);
    puts("PASS a font family of 300 bytes sets its text cold and after typing, and a face added "
         "from a 300-byte path is declared whole");
    return true;
}

/* The publication session's cases (ctest's litryn.publication_session.<subject>.K), in order:
 * editing composed with the native publication stack, each against a cold open. */
static bool publication_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(short_format_typing());
    SESSION_CASE(transformed_span_typing());
    SESSION_CASE(duplicate_named_style());
    SESSION_CASE(style_create_composes());
    SESSION_CASE(composition_settings_compose());
    SESSION_CASE(flat_style_writers());
    SESSION_CASE(document_style_writers());
    SESSION_CASE(opening_reports_its_search());
    SESSION_CASE(tracking_writer_and_caret());
    SESSION_CASE(transforms_writer_and_caret());
    SESSION_CASE(capitals_writer_and_typing());
    SESSION_CASE(variable_font_weights());
    SESSION_CASE(maths_families_listed());
    SESSION_CASE(italic_toggle_writer());
    SESSION_CASE(features_writer_and_typing());
    SESSION_CASE(tracked_units_editing());
    SESSION_CASE(optical_kerning_writer_and_typing());
    SESSION_CASE(kerning_past_invisible_characters());
    SESSION_CASE(lines_broken_at_soft_hyphens());
    SESSION_CASE(desired_writer_and_caret());
    SESSION_CASE(text_overprint_editing());
    SESSION_CASE(text_stroke_editing());
    SESSION_CASE(skip_ink_editing());
    SESSION_CASE(gradient_text_editing());
    SESSION_CASE(paragraph_gradients_editing());
    SESSION_CASE(paragraph_tab_stops_editing());
    SESSION_CASE(regrouped_text_editing());
    SESSION_CASE(paragraph_inks_editing());
    SESSION_CASE(disputed_inks_editing());
    SESSION_CASE(effect_sources_editing());
    SESSION_CASE(large_effect_editing());
    SESSION_CASE(glyph_keyed_effects_editing());
    SESSION_CASE(gradient_lines_editing());
    SESSION_CASE(shape_stroke_and_copy_editing());
    SESSION_CASE(rounded_edges_editing());
    SESSION_CASE(corner_and_styled_editing());
    SESSION_CASE(named_paragraph_box_editing());
    SESSION_CASE(gradient_stroke_editing());
    SESSION_CASE(named_box_records_editing());
    SESSION_CASE(arrange_editing());
    SESSION_CASE(clip_outline_editing());
    SESSION_CASE(long_style_values());
    SESSION_CASE(long_font_family());
    return passed;
}

#undef SESSION_CASE

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    if (argc == 2 && !strcmp(argv[1], "--opentype"))
    {
        /* OpenType features alone, as the full run also runs them. */
        const bool passed = features_writer_and_typing() && optical_kerning_writer_and_typing() &&
                            tracked_units_editing();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    return run_case_lists(argc, argv, session_cases, publication_cases, &fonts);
}
