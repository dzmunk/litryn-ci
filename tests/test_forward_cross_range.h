#ifndef LITRYN_TEST_FORWARD_CROSS_RANGE_H
#define LITRYN_TEST_FORWARD_CROSS_RANGE_H
#include "story_fixture.h"
#include "test_inspection_read.h"

/* Actual evaluator/font/native-range/live transaction oracle. Selection offsets
 * below are independently specified UTF-8 boundaries in the fixture's Text. */
static bool cross_native_ranges(bool direct_story)
{
    static const struct
    {
        const char *body, *expected, *continued, *payload;
        size_t start, end;
        unsigned action;
    } rows[] = {
        {"Abc\n\n\\blankline()\n\ndeF", "AXF", "AXYF", "X", 1, 5, 0},
        {"Abc\n\nMiddle\n\ndeF", "AF", "AYF", "", 1, 11, 0},
        {"Abc\n\nMiddle\n\ndeF", "A\n\nF", "A\n\nYF", "", 1, 11, 1},
        {"Abc\n\n\\blankline()\n\ndeF", "\\blankline", "Y", "", 0, 6, 0},
        {"Abc\n\nMiddle\n\ndeF", "\\blankline\n\n\\blankline", "\\blankline\n\nY", "", 0, 12, 1},
        {"A \\strong{B} C", "X", "XY", "X", 0, 5, 0},
        {"A \\strong{B} C", "\\blankline\n\n\\blankline", "\\blankline\n\nY", "", 0, 5, 1}};

    const char *setup = "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                        "\n"
                        "\\x{";
    const char *suffix = direct_story ? "" : "}";
    if (direct_story)
    {
        setup = "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n\\document(style:basic)\n\n";
    }
    const char *flow = direct_story ? "width:2in,height:1.5in,margin:(top:0.25in,right:0in,"
                                      "bottom:0in,left:0.5in)"
                                    : STORY_FLOW_BODY("1in", "6in");
    test_allocator_state fm = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fm, &fonts, 0));
    for (size_t row = 0; row < sizeof(rows) / sizeof(rows[0]); ++row)
        for (unsigned reverse = 0; reverse < 2; ++reverse)
        {
            char text[512];
            char source[768];
            char expected[768];
            /* Directly in a story, deleting all its text leaves it empty; forwarded Content
             * keeps its paragraph's persistent marker. */
            const char *left = direct_story && !strcmp(rows[row].expected, "\\blankline")
                                   ? ""
                                   : rows[row].expected;
            snprintf(text, sizeof(text), "%s%s%s", setup, rows[row].body, suffix);
            CHECK(story_source(source, sizeof(source), text, flow));
            snprintf(text, sizeof(text), "%s%s%s", setup, left, suffix);
            CHECK(story_source(expected, sizeof(expected), text, flow));
            test_allocator_state memory = {0};
            litryn_live_native_policy native = {.fonts = fonts, .hyphenation = TEST_HYPHENATION};
            litryn_live_policy policy = litryn_live_default_policy();
            policy.native = &native;
            policy.editable = true;
            policy.document.baseline.font_family = "Tinos";
            policy.document.baseline.font_family_length = 5;
            litryn_live_session *session = NULL;
            CHECK(litryn_live_create(test_allocator_make(&memory), 181, &policy, source,
                                     strlen(source), &session) == LITRYN_OK);
            CHECK(litryn_live_trust(session) == LITRYN_OK); /* Its calls run (LANGUAGE §9). */
            litryn_live_report report;
            CHECK(litryn_live_prepare_story(session, 181, 1, 1, "s", &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            litryn_live_snapshot old;
            litryn_live_snapshot next;
            CHECK(litryn_live_snapshot_get(session, true, &old) == LITRYN_OK);
            CHECK(litryn_live_adopt(session, 181, 1, 1, old.publication) == LITRYN_OK);
            litryn_native_edit_view d;
            CHECK(litryn_native_edit_get(old.interaction, &d) == LITRYN_OK);
            size_t stops[2] = {SIZE_MAX, SIZE_MAX};
            for (size_t i = 0; i < d.count * 2; ++i)
            {
                litryn_native_edit_stop stop;
                if (litryn_native_edit_stop_get(old.interaction, d.identity, i, &stop) != LITRYN_OK)
                    continue;
                if (stop.logical == rows[row].start && !stop.after)
                    stops[0] = i;
                if (stop.logical == rows[row].end && stop.after)
                    stops[1] = i;
            }
            CHECK(stops[0] != SIZE_MAX && stops[1] != SIZE_MAX);
            litryn_evaluated_snapshot view;
            CHECK(litryn_evaluated_get(old.view, &view) == LITRYN_OK);
            litryn_live_edit_target request = {
                181,
                1,
                1,
                old.attempt,
                old.publication,
                view.identity.evaluation,
                d.identity.resources,
                test_cell(old.interaction, stops[reverse] / 2).target,
                stops[reverse],
                stops[1 - reverse]};
            litryn_live_update update;
            litryn_authored_edit_measurement work;
            CHECK(litryn_live_edit(session, request, (litryn_live_edit_action)rows[row].action,
                                   rows[row].payload, strlen(rows[row].payload), &update,
                                   &work) == LITRYN_OK &&
                  update.committed && update.revision == 2);
            char actual[768] = {0};
            CHECK(litryn_source_copy(litryn_live_source(session), 2, 0,
                                     litryn_source_length(litryn_live_source(session)),
                                     actual) == LITRYN_OK);
            if (strcmp(actual, expected))
                fprintf(stderr, "selected native row=%zu actual=%s expected=%s\n", row, actual,
                        expected);
            CHECK(!strcmp(actual, expected));
            CHECK(litryn_live_prepare_story(session, 181, 2, 2, "s", &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            CHECK(litryn_live_snapshot_get(session, true, &next) == LITRYN_OK);
            CHECK(litryn_live_adopt(session, 181, 2, 2, next.publication) == LITRYN_OK);
            /* Read the production relocation artifact, not a nearest-stop guess. */
            size_t target = SIZE_MAX;
            size_t stop = SIZE_MAX;
            for (size_t i = 0; i + 32 < next.html_length; ++i)
                if (!memcmp(next.html + i, "\"relocation\":[", 14))
                {
                    char value[96] = {0};
                    const size_t n = next.html_length - i < sizeof(value) - 1 ? next.html_length - i
                                                                              : sizeof(value) - 1;
                    memcpy(value, next.html + i, n);
                    CHECK(sscanf(value, "\"relocation\":[%zu,%zu", &target, &stop) == 2);
                    break;
                }
            CHECK(target != SIZE_MAX && stop != SIZE_MAX);
            CHECK(litryn_native_edit_get(next.interaction, &d) == LITRYN_OK);
            CHECK(litryn_evaluated_get(next.view, &view) == LITRYN_OK);
            CHECK(litryn_live_edit(session, request, (litryn_live_edit_action)rows[row].action,
                                   rows[row].payload, strlen(rows[row].payload), &update,
                                   &work) != LITRYN_OK);
            request = (litryn_live_edit_target){181,
                                                2,
                                                2,
                                                next.attempt,
                                                next.publication,
                                                view.identity.evaluation,
                                                d.identity.resources,
                                                target,
                                                stop,
                                                stop};
            CHECK(litryn_live_edit(session, request, LITRYN_LIVE_EDIT_REPLACE_RANGE, "Y", 1,
                                   &update, &work) == LITRYN_OK &&
                  update.committed && update.revision == 3);
            /* The first text of an emptied body stands on a line of its own. */
            const char *line = direct_story && !*left ? "\n" : "";
            snprintf(text, sizeof(text), "%s%s%s%s%s", setup, line, rows[row].continued, line,
                     suffix);
            CHECK(story_source(expected, sizeof(expected), text, flow));
            memset(actual, 0, sizeof(actual));
            CHECK(litryn_source_copy(litryn_live_source(session), 3, 0,
                                     litryn_source_length(litryn_live_source(session)),
                                     actual) == LITRYN_OK);
            CHECK(!strcmp(actual, expected));
            litryn_live_destroy(session);
            CHECK(!memory.live_count && !memory.metadata_error);
        }
    litryn_font_opentype_destroy(fonts);
    CHECK(!fm.live_count && !fm.metadata_error);
    puts("cross-target native ranges: replacement/deletion/Enter, reverse, exact relocation and "
         "continued typing");
    return true;
}
#endif
