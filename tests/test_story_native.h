#ifndef LITRYN_TEST_STORY_NATIVE_H
#define LITRYN_TEST_STORY_NATIVE_H
#include "authored_edit.h"
#include "forward_range.h"
#include "story_fixture.h"
#include "test_inspection_read.h"
#include "test_output_whole.h"

/* Permission is an explicit application policy. Same source/evaluation/font facts
 * produce identical paint in both modes; source plans independently reject barriers. */
static bool story_native_authority(void)
{
    static const struct
    {
        const char *body;
        size_t story_targets;
        size_t forward_targets;
        bool barrier;
    } rows[] = {
        {"Hello world.", 1, 0, false},
        {"A\\newline()B", 1, 0, false},
        {"A\\newline()\\newline()B", 1, 0, false},
        {"א\\newline()ב", 1, 0, false},
        {"\\command(x, takes: blocks){ return doc.forward(body) }\n"
         "\n"
         "A\\x{X\\newline()Y}B",
         2, 1, true},
        {"\\command(x, takes: inline){ return doc.content({doc.forward(body),doc.forward(body)}) "
         "}\n"
         "\n"
         "A\\x{X\\newline()Y}B",
         2, 0, true},
        {"\\command(x, takes: inline){ return doc.text('X\\nY') }\n"
         "\n"
         "A\\x{Ignored}B",
         2, 0, true},
        {"\\blankline()", 1, 0, false},
        {"\\blankline()\n\nA", 2, 0, false},
        {"A\n\n\\blankline()", 2, 0, false},
        {"\\blankline()\n\n\\blankline()", 2, 0, false},
        {"A \\strong{B} C", 3, 0, false},
        {"\\command(x, takes: inline){ return body }\n"
         "\n"
         "A\\x{X}B",
         2, 0, true},
        {"\\command(x, takes: blocks){ return doc.forward(body) }\n"
         "\n"
         "A\\x{X}B",
         2, 1, true},
        {"\\command(x, takes: inline){ return doc.content({doc.forward(body),doc.forward(body)}) "
         "}\n"
         "\n"
         "A\\x{X}B",
         2, 0, true},
        {"\\command(x, takes: inline){ return doc.text('X') }\n"
         "\n"
         "A\\x{Ignored}B",
         2, 0, true},
    };

    test_allocator_state fm = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fm, &fonts, 0));
    for (size_t row = 0; row < sizeof(rows) / sizeof(rows[0]); ++row)
    {
        fixture f;
        char text[1024];
        char source[1400];
        const int n = snprintf(
            text, sizeof(text),
            "\\style(basic,font-family:\"Tinos\")\n\\document(style:basic)\n\n%s", rows[row].body);
        CHECK(n > 0 && (size_t)n < sizeof(text));
        CHECK(story_source(source, sizeof(source), text, STORY_FLOW_BODY("3in", "1in")));
        CHECK(create(&f, source, 0));
        litryn_publishing_report graph;
        litryn_document_report document;
        CHECK(story_document(&f, 0, &graph, &document));
        test_allocator_state memory = {0};
        litryn_native_presentation frames[2] = {{0}};
        litryn_native_report reports[2];
        const litryn_evaluated_limits limits = {4000000, 200000, 2000000, 1000, 64000000};
        for (size_t mode = 0; mode < 2; ++mode)
        {
            litryn_live_native_policy policy = story_policy(fonts, graph.result, 0);
            policy.direct_story = mode != 0;
            CHECK(litryn_native_presentation_create(test_allocator_make(&memory), document.result,
                                                    f.source, f.syntax, f.authored, mode + 1,
                                                    &policy, limits, 16000000, NULL, &frames[mode],
                                                    &reports[mode]) == LITRYN_OK);
            CHECK(litryn_forward_target_count(&frames[mode].edits) ==
                  rows[row].forward_targets + (mode ? rows[row].story_targets : 0));
        }
        litryn_text_display_view display[2];
        CHECK(litryn_text_display_get(litryn_render_frame_display(frames[0].frame), &display[0]) ==
              LITRYN_OK);
        CHECK(litryn_text_display_get(litryn_render_frame_display(frames[1].frame), &display[1]) ==
              LITRYN_OK);
        CHECK(display[0].draw_count == display[1].draw_count &&
              display[0].line_count == display[1].line_count &&
              display[0].cluster_count == display[1].cluster_count &&
              display[0].page_count == display[1].page_count);
        for (size_t i = 0; i < display[0].cluster_count; ++i)
        {
            const litryn_glyph_geometry_cluster a =
                litryn_text_display_cluster_at(&display[0], i).geometry;
            const litryn_glyph_geometry_cluster b =
                litryn_text_display_cluster_at(&display[1], i).geometry;
            CHECK(a.inline_start == b.inline_start && a.inline_end == b.inline_end &&
                  a.page == b.page && a.line == b.line && a.glyph_count == b.glyph_count);
        }
        litryn_inspection_view inspection;
        litryn_inspection_work inspection_work;
        CHECK(litryn_native_inspection_get(frames[1].inspection, &inspection, &inspection_work) ==
              LITRYN_OK);
        size_t direct = 0;
        for (size_t i = 0; i < inspection.region_count; ++i)
        {
            const litryn_inspection_region r = test_region(frames[1].inspection, i);
            if (r.direct_source)
            {
                CHECK(r.ordinary && !r.layout_generated && !r.contributor_count &&
                      r.edit_state == LITRYN_INSPECTION_EDIT_TARGET);
                ++direct;
            }
        }
        CHECK(direct != 0);
        for (size_t i = 0; i < litryn_forward_target_count(&frames[1].edits); ++i)
        {
            const litryn_forward_target target =
                litryn_forward_target_at(&frames[1].edits, NULL, i);
            if (target.kind != LITRYN_FORWARD_TARGET_BLANKLINE)
                continue;
            const bool sole = !strcmp(rows[row].body, "\\blankline()");
            for (unsigned action = 2; action <= 3; ++action)
            {
                test_allocator_state planned = {0};
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_authored_edit_disposition disposition;
                litryn_authored_edit_capability capability;
                const litryn_authored_edit_selection selection = {target.marker_origin.start, 0,
                                                                  LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                                  LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
                const litryn_forward_limits editing = {10000,  200000,  2000000, 64000000,
                                                       100000, 1000000, 10000,   10000};
                CHECK(litryn_forward_target_plan(
                          test_allocator_make(&planned), &frames[1].edits,
                          litryn_render_frame_semantics(frames[1].frame), f.source, f.syntax,
                          f.authored, i, selection, action, LITRYN_AUTHORED_EDIT_LINE_LF, NULL, 0,
                          editing, &plan, &disposition, &capability, NULL) == LITRYN_OK);
                /* Removing a sole marker leaves the story empty, which is a valid edit. */
                CHECK(capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
                      disposition == LITRYN_AUTHORED_EDIT_PREPARED && plan != NULL);
                litryn_authored_text_edit_plan_destroy(plan);
                CHECK(!planned.live_count && !planned.metadata_error);
                if (sole)
                    for (size_t site = 1; site <= planned.attempts; ++site)
                    {
                        test_allocator_state fail = {.fail_on_attempt = site};
                        plan = NULL;
                        disposition = LITRYN_AUTHORED_EDIT_PREPARED;
                        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
                        CHECK(litryn_forward_target_plan(
                                  test_allocator_make(&fail), &frames[1].edits,
                                  litryn_render_frame_semantics(frames[1].frame), f.source,
                                  f.syntax, f.authored, i, selection, action,
                                  LITRYN_AUTHORED_EDIT_LINE_LF, NULL, 0, editing, &plan,
                                  &disposition, &capability, NULL) == LITRYN_ERROR_OUT_OF_MEMORY);
                        CHECK(!plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
                              capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET &&
                              !fail.live_count && !fail.metadata_error);
                    }
            }
        }
        if (!rows[row].barrier && strstr(rows[row].body, "\\newline"))
        {
            litryn_native_edit_view edit;
            CHECK(litryn_native_edit_get(frames[1].interaction.geometry, &edit) == LITRYN_OK);
            size_t bridges = 0, anchor = SIZE_MAX, focus = SIZE_MAX, last = 0;
            for (size_t i = 0; i < edit.count; ++i)
            {
                const litryn_native_edit_cell cell_value =
                    test_cell(frames[1].interaction.geometry, i);
                const litryn_native_edit_cell *cell = &cell_value;
                if (cell->kind == LITRYN_NATIVE_EDIT_SOURCE_BREAK)
                {
                    ++bridges;
                    CHECK(cell->length == 1);
                    continue;
                }
                for (size_t edge = 0; edge < (cell->kind == LITRYN_NATIVE_EDIT_HARDLINE ? 1u : 2u);
                     ++edge)
                {
                    litryn_native_edit_stop stop;
                    CHECK(litryn_native_edit_stop_get(frames[1].interaction.geometry, edit.identity,
                                                      2 * i + edge, &stop) == LITRYN_OK);
                    if (!stop.logical)
                        anchor = stop.id;
                    if (stop.logical > last)
                    {
                        last = stop.logical;
                        focus = stop.id;
                    }
                }
            }
            size_t count = 0, work = 0;
            const bool consecutive = strstr(rows[row].body, "\\newline()\\newline") != NULL;
            CHECK(bridges == (consecutive ? 2u : 1u) && anchor != SIZE_MAX && focus != SIZE_MAX &&
                  litryn_native_edit_range(frames[1].interaction.geometry, edit.identity, anchor,
                                           focus, (litryn_inspection_scratch){0}, NULL, 0, &count,
                                           &work) == LITRYN_OK &&
                  count == (consecutive ? 3u : 2u));
        }
        if (rows[row].barrier)
        {
            size_t first = SIZE_MAX;
            size_t last = SIZE_MAX;
            for (size_t i = 0; i < litryn_forward_target_count(&frames[1].edits); ++i)
            {
                const litryn_visual_authority a =
                    ((const litryn_visual_authority *)frames[1]
                         .edits.authorities
                         .data)[litryn_forward_target_at(&frames[1].edits, NULL, i).authority];
                if (a.kind == LITRYN_VISUAL_DIRECT_STORY)
                {
                    if (first == SIZE_MAX)
                        first = i;
                    last = i;
                }
            }
            CHECK(first != SIZE_MAX && last != first);
            litryn_authored_origin a;
            litryn_authored_origin b;
            CHECK(litryn_edit_node_whole(
                      f.authored, litryn_forward_target_at(&frames[1].edits, NULL, first).owner,
                      &a) == LITRYN_OK);
            CHECK(litryn_edit_node_whole(
                      f.authored, litryn_forward_target_at(&frames[1].edits, NULL, last).owner,
                      &b) == LITRYN_OK);
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_authored_edit_capability capability;
            litryn_authored_edit_measurement work;
            litryn_editor_range_measurement unicode;
            CHECK(litryn_forward_range_plan(
                      test_allocator_make(&memory), &frames[1].edits,
                      litryn_render_frame_semantics(frames[1].frame), f.source, f.syntax,
                      f.authored, first, last,
                      (litryn_authored_edit_selection){a.start, b.start + b.length - a.start,
                                                       LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                       LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
                      0, LITRYN_AUTHORED_EDIT_LINE_LF, "Z", 1,
                      (litryn_forward_limits){10000, 200000, 2000000, 64000000, 100000, 1000000,
                                              10000, 10000},
                      &plan, &disposition, &capability, &work, &unicode) == LITRYN_OK);
            CHECK(!plan && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED);
        }
        litryn_native_presentation_destroy(&frames[0]);
        litryn_native_presentation_destroy(&frames[1]);
        litryn_document_destroy(document.result);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    litryn_font_opentype_destroy(fonts);
    CHECK(!fm.live_count && !fm.metadata_error);
    puts("PASS explicit story/forward authority, unchanged lower geometry, "
         "generic/repeated/generated barriers");
    return true;
}

/* Real evaluation/capture varies independent story owners; work must grow with
 * targets and indexed ownership depth, not targets times all body siblings. */
static bool story_capture_locality(void)
{
    const size_t counts[] = {1, 101, 1001};
    test_allocator_state fm = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fm, &fonts, 0));
    for (size_t row = 0; row < 3; ++row)
    {
        char text[10000] = "\\style(basic,font-family:\"Tinos\")\n\\document(style:basic)\n\n";
        for (size_t i = 0; i < counts[row]; ++i)
            strcat(text, "Abc.\n\n");
        char source[10200];
        CHECK(story_source(source, sizeof(source), text, STORY_FLOW_BODY("3in", "400in")));
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_publishing_report graph;
        litryn_document_report document;
        CHECK(story_document(&f, 0, &graph, &document));
        /* A thousand paragraphs keep a thousand lines' stop sources, a chunk each. */
        test_allocator_state memory = {0};
        litryn_native_presentation frame = {0};
        litryn_native_report report;
        const litryn_live_native_policy policy = story_policy(fonts, graph.result, 0);
        const litryn_evaluated_limits limits = {4000000, 200000, 2000000, 1000, 64000000};
        CHECK(litryn_native_presentation_create(test_allocator_make(&memory), document.result,
                                                f.source, f.syntax, f.authored, 1, &policy, limits,
                                                16000000, NULL, &frame, &report) == LITRYN_OK);
        CHECK(litryn_forward_target_count(&frame.edits) == counts[row]);
        size_t levels = 0;
        for (size_t n = counts[row]; n; n /= 2)
            ++levels;
        CHECK(frame.edits.planner_records <= counts[row] * (100 + 4 * levels));
        printf("story capture targets=%zu records=%zu bytes=%zu visits=%zu\n", counts[row],
               frame.edits.planner_records, frame.edits.planner_bytes, frame.edits.visits);
        litryn_native_presentation_destroy(&frame);
        litryn_document_destroy(document.result);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    litryn_font_opentype_destroy(fonts);
    CHECK(!fm.live_count && !fm.metadata_error);
    return true;
}

static bool story_native_packet(const char *packet_path, const char *answers_path,
                                unsigned composition, const char *html_path)
{
    const char *text = "\\style(basic,font-family:\"Tinos\")\n\\document(style:basic)"
                       "\n\nHello \\strong{world}.\n\n\\blankline()\n\nLast.";
    char configured[2048];
    if (composition)
    {
        const int n = snprintf(
            configured, sizeof(configured),
            "\\style(basic, "
            "font-family:\"Tinos\",font-size:12pt,align:justify%s)\n\\document(style: "
            "basic)\n\n"
            "%sTypography begins with words and spaces. A paragraph can choose its lines together "
            "so that a short \\strong{word} on one line leaves more room for the next sentence. "
            "The native engine measures every glyph from the supplied font."
            "\n\n\\blankline()\n\nLast.",
            composition == 3 ? ",glyph-scaling:(min:99%,max:101%),letter-spacing:(min:-0.4%,"
                               "max:0.8%),protrusion:true,word-spacing:(min:100%,max:100%)"
                             : "",
            composition == 3 ? "“" : "");
        CHECK(n > 0 && (size_t)n < sizeof(configured));
        text = configured;
    }
    if (composition == 4)
    {
        text = "\\style(basic, "
               "font-family:\"Tinos\",font-size:12pt,language:\"en-us\",align:"
               "justify,"
               "hyphenate:true)\n\\document(style: basic)\n\n"
               "Some hyphenation \\strong{word}.\n\n\\blankline()\n\nLast.";
    }
    /* A 2.5in body inside 0.25in margins; the hyphenation fixture's measure is 1in. The
     * generated page is tall enough to hold the whole story. */
    char source[2400];
    CHECK(story_source(
        source, sizeof(source), text,
        composition == 4 ? "width:2.5in,height:12in,margin:(top:0.25in,right:0.75in,bottom:0.25in,"
                           "left:0.75in)"
                         : "width:3in,height:12in,margin:0.25in"));
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    litryn_document_report document;
    CHECK(story_document(&f, 0, &graph, &document));
    test_allocator_state memory = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&memory, &fonts, 0));
    const litryn_live_native_policy policy = story_policy(fonts, graph.result, 0);
    const litryn_evaluated_limits limits = {4000000, 200000, 2000000, 1000, 64000000};
    litryn_native_presentation frame = {0};
    litryn_native_report report;
    CHECK(litryn_native_presentation_create(test_allocator_make(&memory), document.result, f.source,
                                            f.syntax, f.authored, 1, &policy, limits, 16000000,
                                            NULL, &frame, &report) == LITRYN_OK);
    CHECK(litryn_forward_target_count(&frame.edits) == 5);
    if (composition)
    {
        CHECK(report.layout.optimized);
        if (composition == 3)
            CHECK(report.layout.expanded_fragments && report.layout.tracked_pairs &&
                  report.layout.optical_edges);
        else
            CHECK(report.layout.adjusted_spaces);
        if (composition == 4)
            CHECK(report.layout.automatic_breaks);
    }
    if (html_path)
    {
        FILE *html = fopen(html_path, "wb");
        CHECK(html && fwrite(frame.html.data, 1, frame.html.length, html) == frame.html.length &&
              !fclose(html));
    }
    litryn_native_edit_view d;
    CHECK(litryn_native_edit_get(frame.interaction.geometry, &d) == LITRYN_OK);
    litryn_vector packet = {0};
    CHECK(litryn_native_inspection_encode(test_allocator_make(&memory), frame.inspection,
                                          frame.interaction.geometry, 16000000,
                                          &packet) == LITRYN_OK);
    FILE *file = fopen(packet_path, "wb");
    CHECK(file && fwrite(packet.data, 1, packet.length, file) == packet.length && !fclose(file));
    file = fopen(answers_path, "w");
    CHECK(file);
    for (size_t i = 0; i < d.count; ++i)
    {
        const litryn_native_edit_cell cell = test_cell(frame.interaction.geometry, i);
        const litryn_i64 x = cell.left + (cell.right - cell.left) / 2;
        const litryn_i64 y = cell.top + (cell.bottom - cell.top) / 2;
        litryn_inspection_hit inspected;
        CHECK(litryn_native_inspection_hit(frame.inspection, d.identity, cell.page, x, y,
                                           (litryn_inspection_scratch){0}, NULL, 0,
                                           &inspected) == LITRYN_OK);
        litryn_native_edit_hit hit = {0};
        if (inspected.edit_state == LITRYN_INSPECTION_EDIT_TARGET)
        {
            CHECK(litryn_native_edit_frame_point(frame.interaction.geometry, d.identity,
                                                 inspected.edit_target, SIZE_MAX, cell.page, x, y,
                                                 &hit) == LITRYN_OK);
        }
        fprintf(file, "p %zu %" PRId64 " %" PRId64 " %u %zu %u %zu %zu\n", (size_t)cell.page, x, y,
                (unsigned)inspected.edit_state, inspected.edit_target, (unsigned)hit.outcome,
                hit.stop.id, inspected.visits + hit.visits);
        for (size_t edge = 0; edge < 2; ++edge)
        {
            for (unsigned direction = 0; direction < 2; ++direction)
            {
                hit = (litryn_native_edit_hit){0};
                const litryn_result r = litryn_native_edit_word_move(
                    frame.interaction.geometry, d.identity, i * 2 + edge,
                    (litryn_native_edit_word_direction)direction, &hit);
                fprintf(file, "w %zu %u %u %u %zu %zu\n", i * 2 + edge, direction, (unsigned)r,
                        (unsigned)hit.outcome, hit.stop.id, hit.visits);
            }
        }
    }
    litryn_inspection_view regions;
    litryn_inspection_work region_work;
    CHECK(litryn_native_inspection_get(frame.inspection, &regions, &region_work) == LITRYN_OK);
    for (size_t i = 0; i < regions.region_count; ++i)
    {
        const litryn_inspection_region region_value = test_region(frame.inspection, i);
        const litryn_inspection_region *region = &region_value;
        if (!region->layout_generated)
            continue;
        const litryn_i64 x = region->left + (region->right - region->left) / 2;
        const litryn_i64 y = region->top + (region->bottom - region->top) / 2;
        litryn_inspection_hit hit;
        CHECK(litryn_native_inspection_hit(frame.inspection, d.identity, region->page, x, y,
                                           (litryn_inspection_scratch){0}, NULL, 0,
                                           &hit) == LITRYN_OK);
        CHECK(hit.edit_state != LITRYN_INSPECTION_EDIT_TARGET);
        fprintf(file, "p %zu %" PRId64 " %" PRId64 " %u %zu 0 0 %zu\n", (size_t)region->page, x, y,
                (unsigned)hit.edit_state, hit.edit_target, hit.visits);
    }
    for (unsigned reverse = 0; reverse < 2; ++reverse)
    {
        size_t scratch[512];
        size_t cells[512];
        size_t count;
        size_t visits;
        CHECK(d.count < 512);
        const size_t anchor = reverse ? d.count * 2 - 1 : 0;
        const size_t focus = reverse ? 0 : d.count * 2 - 1;
        CHECK(litryn_native_edit_range(frame.interaction.geometry, d.identity, anchor, focus,
                                       (litryn_inspection_scratch){scratch, 512}, cells, 512,
                                       &count, &visits) == LITRYN_OK);
        size_t expected = 0;
        for (size_t i = 0; i < d.count; ++i)
        {
            if (!test_cell(frame.interaction.geometry, i).suppressed)
            {
                CHECK(expected < count && cells[expected++] == i);
            }
        }
        CHECK(count == expected);
        fprintf(file, "r %zu %zu %zu %zu", anchor, focus, count, visits);
        for (size_t i = 0; i < count; ++i)
        {
            fprintf(file, " %zu", cells[i]);
        }
        fputc('\n', file);
    }
    CHECK(!fclose(file));
    litryn_vector_destroy(&packet);
    litryn_native_presentation_destroy(&frame);
    litryn_font_opentype_destroy(fonts);
    litryn_document_destroy(document.result);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

static bool story_native_formatting(void)
{
    static const struct
    {
        const char *text;
        const char *expected;
        unsigned kind;
        unsigned state;
        bool capable;
    } rows[] = {
        {"Hello world.", "Hello \\strong{world}.", 0, 1, true},
        {"Hello \\strong{world}.", "Hello world.", 0, 0, true},
        {"Hello \\emph{world}.", "Hello \\strong{\\emph{world}}.", 0, 1, true},
        {"Hello world.", "Hello \\emph{world}.", 1, 1, true},
        {"Hello \\emph{world}.", "Hello world.", 1, 0, true},
        {"\\command(x, takes: blocks){ return doc.forward(body) }\n"
         "\n"
         "\\x{world}",
         "\\command(x, takes: blocks){ return doc.forward(body) }\n"
         "\n"
         "\\x{\\strong{world}}",
         0, 1, true},
        {"\\command(x, takes: inline){ return doc.strong({body=doc.forward(body)}) }\n"
         "\n"
         "\\x{world}",
         "\\command(x, takes: inline){ return doc.strong({body=doc.forward(body)}) }\n"
         "\n"
         "\\x{\\format(font-weight: 400){world}}",
         0, 0, true},
        {"\\style(basic,font-family:\"Tinos\",font-weight:700)\n\\document(style:basic)\n\nworld",
         "\\style(basic,font-family:\"Tinos\",font-weight:700)\n\\document(style:basic)\n\n"
         "\\format(font-weight: 400){world}",
         0, 0, true},
        {"\\command(x, takes: inline){ return body }\n"
         "\n"
         "\\x{world}",
         "", 0, 1, false},
    };

    test_allocator_state fm = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fm, &fonts, 0));
    for (size_t row = 0; row < sizeof(rows) / sizeof(rows[0]); ++row)
    {
        size_t sites = 0;
        size_t precommit = 0;
        size_t committed = 0;
        char source[512];
        char wanted[512];
        CHECK(story_source(source, sizeof(source), rows[row].text, STORY_FLOW_BODY("3in", "1in")));
        CHECK(story_source(wanted, sizeof(wanted), rows[row].expected,
                           STORY_FLOW_BODY("3in", "1in")));
        /* A complete ON/OFF batch, including shared source staging, is swept.
         * Other independent semantic rows execute once. */
        for (size_t failure = 0; failure <= sites; ++failure)
        {
            test_allocator_state memory = {0};
            const litryn_live_native_policy native = {.fonts = fonts,
                                                      .hyphenation = TEST_HYPHENATION};
            litryn_live_policy policy = litryn_live_default_policy();
            policy.native = &native;
            policy.editable = true;
            policy.document.baseline.font_family = "Tinos";
            policy.document.baseline.font_family_length = 5;
            litryn_live_session *session = NULL;
            CHECK(litryn_live_create(test_allocator_make(&memory), 919, &policy, source,
                                     strlen(source), &session) == LITRYN_OK);
            CHECK(litryn_live_trust(session) == LITRYN_OK); /* Its calls run (LANGUAGE §9). */
            litryn_live_report report;
            CHECK(litryn_live_prepare(session, 919, 1, 1, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            litryn_live_snapshot snapshot;
            CHECK(litryn_live_snapshot_get(session, true, &snapshot) == LITRYN_OK);
            CHECK(litryn_live_adopt(session, 919, 1, 1, snapshot.publication) == LITRYN_OK);
            const char *word = strstr(source, "world");
            CHECK(word != NULL);
            const size_t word_start = (size_t)(word - source);
            const litryn_live_format_selection selection = {
                .target = {.epoch = 919, .revision = 1},
                .source = {word_start, 5, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                           LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
            litryn_live_format_info info;
            litryn_live_update update;
            litryn_authored_edit_post_selection post;
            if (!row && !failure)
            {
                const size_t allocations = memory.attempts;
                litryn_authored_edit_selection revealed = {.start = 999};
                litryn_live_edit_target location = {.epoch = 999};
                CHECK(litryn_live_reveal(session, selection, &revealed, &location) == LITRYN_OK);
                CHECK(revealed.start == word_start && revealed.length == 5 &&
                      location.epoch == 919);
                litryn_live_format_selection back = {.visual = true, .target = location};
                CHECK(litryn_live_reveal(session, back, &revealed, &location) == LITRYN_OK);
                CHECK(revealed.start == word_start && revealed.length == 5);
                back.target.revision = 0;
                revealed.start = 999;
                CHECK(litryn_live_reveal(session, back, &revealed, &location) ==
                          LITRYN_ERROR_REVISION_MISMATCH &&
                      revealed.start == 999 && memory.attempts == allocations);
            }
            if (row == 5 && !failure)
            {
                litryn_authored_edit_selection revealed;
                litryn_live_edit_target location;
                CHECK(litryn_live_reveal(session, selection, &revealed, &location) == LITRYN_OK);
                location.target = 0;
                location.anchor = 0;
                location.focus = 0;
                CHECK(litryn_live_reveal_component(session, location, &revealed) == LITRYN_OK);
                const char *invocation = strstr(source, "\\x{world}");
                CHECK(invocation && revealed.start == (size_t)(invocation - source) &&
                      revealed.length == strlen("\\x{world}"));
                location.target = SIZE_MAX;
                revealed.start = 999;
                CHECK(litryn_live_reveal_component(session, location, &revealed) ==
                          LITRYN_ERROR_INVALID_ARGUMENT &&
                      revealed.start == 999);
            }
            CHECK(litryn_live_format(session, selection,
                                     (litryn_authored_wrapper_kind)rows[row].kind, false,
                                     (litryn_authored_edit_wrapper_state)rows[row].state, false,
                                     &info, &update, &post) == LITRYN_OK);
            CHECK((rows[row].state ? info.set_on : info.set_off) == rows[row].capable);
            CHECK(litryn_live_get(session).revision == 1 && !update.committed);
            if (row == 1 && !failure)
            {
                CHECK(litryn_live_format(session, selection, LITRYN_AUTHORED_WRAPPER_STRONG, true,
                                         LITRYN_AUTHORED_EDIT_WRAPPER_ON, false, &info, &update,
                                         &post) == LITRYN_OK &&
                      !update.committed && litryn_live_get(session).revision == 1);
            }
            const size_t before = memory.attempts;
            if (failure)
                memory.fail_on_attempt = before + failure;
            info =
                (litryn_live_format_info){.reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_BLOCK};
            update = (litryn_live_update){.revision = 999};
            post = (litryn_authored_edit_post_selection){.revision = 999};
            const litryn_result r = litryn_live_format(
                session, selection, (litryn_authored_wrapper_kind)rows[row].kind, true,
                (litryn_authored_edit_wrapper_state)rows[row].state, false, &info, &update, &post);
            if (!failure && row < 2)
                sites = memory.attempts - before;
            if (r != LITRYN_OK)
            {
                CHECK(failure && r == LITRYN_ERROR_OUT_OF_MEMORY && update.revision == 999 &&
                      post.revision == 999 &&
                      info.reason == LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_BLOCK &&
                      litryn_live_get(session).revision == 1);
                ++precommit;
            }
            else if (rows[row].capable)
            {
                CHECK(update.committed && update.revision == 2);
                char actual[512] = {0};
                CHECK(litryn_source_length(litryn_live_source(session)) < sizeof(actual));
                CHECK(litryn_source_copy(litryn_live_source(session), 2, 0,
                                         litryn_source_length(litryn_live_source(session)),
                                         actual) == LITRYN_OK);
                CHECK(!strcmp(actual, wanted));
                ++committed;
            }
            else
                CHECK(!update.committed && litryn_live_get(session).revision == 1);
            memory.fail_on_attempt = 0;
            if (r != LITRYN_OK)
            {
                CHECK(litryn_live_format(session, selection,
                                         (litryn_authored_wrapper_kind)rows[row].kind, true,
                                         (litryn_authored_edit_wrapper_state)rows[row].state, false,
                                         &info, &update, &post) == LITRYN_OK &&
                      update.committed);
            }
            litryn_live_destroy(session);
            CHECK(!memory.live_count && !memory.metadata_error);
        }
        printf("native formatting row=%zu allocations=%zu precommit=%zu committed=%zu\n", row,
               sites, precommit, committed);
    }
    litryn_font_opentype_destroy(fonts);
    CHECK(!fm.live_count && !fm.metadata_error);
    return true;
}

static bool story_native_deletion(void)
{
    static const struct
    {
        const char *source;
        size_t start;
        size_t length;
        const char *expected;
    } rows[] = {{"abc", 2, 1, "ab"},
                {"abc", 0, 1, "bc"},
                {"abc", 1, 1, "ac"},
                {"abc", 0, 3, "\\blankline"},
                {"FirstXYZ section.", 15, 1, "FirstXYZ sectio."},
                {"FirstXYZ section.", 16, 1, "FirstXYZ section"},
                {"FirstXYZ section.", 0, 17, "\\blankline"}};

    test_allocator_state fm = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fm, &fonts, 0));
    for (size_t scenario = 0; scenario < 3 * sizeof(rows) / sizeof(rows[0]); ++scenario)
    {
        const size_t row = scenario / 3;
        static const char *const prefixes[] = {
            "",
            "\\command(x, takes: blocks){ return doc.forward(body) }\n"
            "\n"
            "\\x{",
            ("\\command(x, takes: inline){ return "
             "doc.strong({body=doc.content({doc.text('Note: '),doc.forward(body)})}) }\n"
             "\n"
             "\\x{")};
        const char *prefix = prefixes[scenario % 3];
        const char *suffix = scenario % 3 ? "}" : "";
        /* Directly in a story, deleting all its text leaves it empty; other Content keeps
         * its paragraph's persistent marker. */
        const char *left =
            !(scenario % 3) && !strcmp(rows[row].expected, "\\blankline") ? "" : rows[row].expected;
        char text[512];
        char original[1024];
        char expected[1024];
        CHECK(snprintf(text, sizeof(text), "%s%s%s", prefix, rows[row].source, suffix) > 0);
        CHECK(story_source(original, sizeof(original), text, STORY_FLOW_BODY("3in", "1in")));
        CHECK(snprintf(text, sizeof(text), "%s%s%s", prefix, left, suffix) >= 0);
        CHECK(story_source(expected, sizeof(expected), text, STORY_FLOW_BODY("3in", "1in")));
        const char *selected = strstr(original, rows[row].source);
        CHECK(selected != NULL);
        test_allocator_state memory = {0};
        const litryn_live_native_policy native = {.fonts = fonts, .hyphenation = TEST_HYPHENATION};
        litryn_live_policy policy = litryn_live_default_policy();
        policy.native = &native;
        policy.editable = true;
        policy.document.baseline.font_family = "Tinos";
        policy.document.baseline.font_family_length = 5;
        litryn_live_session *session = NULL;
        CHECK(litryn_live_create(test_allocator_make(&memory), 919, &policy, original,
                                 strlen(original), &session) == LITRYN_OK);
        CHECK(litryn_live_trust(session) == LITRYN_OK); /* Its calls run (LANGUAGE §9). */
        litryn_live_report report;
        CHECK(litryn_live_prepare(session, 919, 1, 1, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_snapshot snapshot;
        CHECK(litryn_live_snapshot_get(session, true, &snapshot) == LITRYN_OK);
        CHECK(litryn_live_adopt(session, 919, 1, 1, snapshot.publication) == LITRYN_OK);
        const litryn_live_format_selection selection = {
            .target = {.epoch = 919, .revision = 1},
            .source = {(size_t)(selected - original) + rows[row].start, rows[row].length,
                       LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
        litryn_authored_edit_selection revealed;
        litryn_live_edit_target target;
        CHECK(litryn_live_reveal(session, selection, &revealed, &target) == LITRYN_OK);
        litryn_live_update update;
        litryn_authored_edit_measurement work;
        const litryn_result deleted = litryn_live_edit(
            session, target, LITRYN_LIVE_EDIT_REPLACE_RANGE, NULL, 0, &update, &work);
        printf("native same-target deletion scenario=%zu result=%d\n", scenario, (int)deleted);
        CHECK(deleted == LITRYN_OK && update.committed);
        char actual[512] = {0};
        CHECK(litryn_source_length(litryn_live_source(session)) < sizeof(actual));
        CHECK(litryn_source_copy(litryn_live_source(session), 2, 0,
                                 litryn_source_length(litryn_live_source(session)),
                                 actual) == LITRYN_OK);
        CHECK(!strcmp(actual, expected));
        CHECK(litryn_live_prepare(session, 919, 2, 2, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(litryn_live_snapshot_get(session, true, &snapshot) == LITRYN_OK);
        const size_t relocated = snapshot_count(&snapshot, "\"relocation\":[0,");
        CHECK(relocated && relocated != SIZE_MAX);
        CHECK(snapshot_count(&snapshot, "\"relocationInitial\":true") == 0);
        litryn_live_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    litryn_font_opentype_destroy(fonts);
    CHECK(!fm.live_count && !fm.metadata_error);
    return true;
}

static bool story_native_settings_placement(void)
{
#define PLACEMENT_FLOW STORY_FLOW_BODY("3in", "1in")
    static const char *const sources[] = {"\\style(basic,align:start)\n\\document(style:basic)\n\n"
                                          "\\paginate(s," PLACEMENT_FLOW "){Hello world.}\n",
                                          "\\paginate(s," PLACEMENT_FLOW "){Hello world.}\n\n"
                                          "\\style(basic,align:start)\n\\document(style:basic)\n",
                                          "\\paginate(a," PLACEMENT_FLOW "){First.}\n\n"
                                          "\\style(basic,align:start)\n\\document(style:basic)\n\n"
                                          "\\paginate(s," PLACEMENT_FLOW "){Hello world.}\n"};
#undef PLACEMENT_FLOW
    test_allocator_state fm = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fm, &fonts, 0));
    for (size_t row = 0; row < 6; ++row)
    {
        const char *source = sources[row / 2];
        const size_t length = row % 2 ? 5 : 0;
        const size_t position = (size_t)(strstr(source, "world") - source) + (length ? 0u : 2u);
        const size_t setting = (size_t)(strstr(source, "align:start") - source) + 6;
        test_allocator_state memory = {0};
        const litryn_live_native_policy native = {.fonts = fonts, .hyphenation = TEST_HYPHENATION};
        litryn_live_policy policy = litryn_live_default_policy();
        policy.native = &native;
        policy.editable = true;
        policy.document.baseline.font_family = "Tinos";
        policy.document.baseline.font_family_length = 5;
        litryn_live_session *session = NULL;
        CHECK(litryn_live_create(test_allocator_make(&memory), 919, &policy, source, strlen(source),
                                 &session) == LITRYN_OK);
        CHECK(litryn_live_trust(session) == LITRYN_OK); /* Its calls run (LANGUAGE §9). */
        litryn_live_report report;
        CHECK(litryn_live_prepare(session, 919, 1, 1, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_snapshot snapshot;
        CHECK(litryn_live_snapshot_get(session, true, &snapshot) == LITRYN_OK);
        CHECK(litryn_live_adopt(session, 919, 1, 1, snapshot.publication) == LITRYN_OK);
        litryn_live_format_selection selection = {
            .target = {.epoch = 919, .revision = 1},
            .source = {position, length, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                       length ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                              : LITRYN_AUTHORED_EDIT_BEFORE_NEXT}};
        litryn_authored_edit_selection revealed;
        litryn_live_edit_target target;
        CHECK(litryn_live_reveal(session, selection, &revealed, &target) == LITRYN_OK);
        litryn_live_update update = {.revision = 937};
        const litryn_source_edit overlap = {position, 1, "Z", 1};
        CHECK(litryn_live_config_apply_edits(session, 1, &overlap, 1, &target, &update) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              update.revision == 937 && litryn_live_get(session).revision == 1);
        const litryn_source_edit setting_edit = {setting, 5, "justify", 7};
        CHECK(litryn_live_config_apply_edits(session, 1, &setting_edit, 1, &target, &update) ==
                  LITRYN_OK &&
              update.committed);
        CHECK(litryn_live_config_apply_edits(session, 2, &setting_edit, 1, &target, &update) ==
              LITRYN_ERROR_REVISION_MISMATCH);
        CHECK(litryn_live_prepare(session, 919, 2, 2, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(litryn_live_snapshot_get(session, true, &snapshot) == LITRYN_OK);
        CHECK(litryn_live_adopt(session, 919, 2, 2, snapshot.publication) == LITRYN_OK);
        selection.target.revision = 2;
        selection.source.start += setting < position ? 2u : 0u;
        CHECK(litryn_live_reveal(session, selection, &revealed, &target) == LITRYN_OK);
        char expected[96];
        CHECK(snprintf(expected, sizeof(expected), "\"relocation\":[%zu,%zu]", target.target,
                       target.anchor) > 0);
        const size_t relocated = snapshot_count(&snapshot, expected);
        CHECK(relocated && relocated != SIZE_MAX);
        CHECK(snprintf(expected, sizeof(expected), "\"relocationFocus\":%zu", target.focus) > 0);
        if (length)
        {
            const size_t focus = snapshot_count(&snapshot, expected);
            CHECK(focus && focus != SIZE_MAX);
        }
        litryn_live_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    litryn_font_opentype_destroy(fonts);
    CHECK(!fm.live_count && !fm.metadata_error);
    puts("PASS root configuration before/between/after stories: exact caret/range relocation; "
         "overlap and stale refusal");
    return true;
}

/* A named style as the paragraph's, or as the selected text's. */
static litryn_result style_selected(litryn_live_session *session, bool paragraph,
                                    litryn_live_format_selection selected, const char *name,
                                    litryn_live_format_info *info, litryn_live_update *update,
                                    litryn_authored_edit_post_selection *post)
{
    return paragraph ? litryn_live_paragraph_style(session, selected, name, info, update, post)
                     : litryn_live_named_style(session, selected, name, false, info, update, post);
}

static bool native_named_selection(bool paragraph)
{
    const char source[] =
        "\\style(basic,align:justify,composer:line)\n"
        "\\document(style:basic)\n"
        "\\style(accent,font-size:18pt,italic:true)\n"
        "\\page(p,width:8in,height:10in,bleed:0in){\n"
        "  \\frame(f,x:1in,y:1in,width:4in,height:2in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(s,through:[f]){Hello world.}\n"
        "\n";
    test_allocator_state fm = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fm, &fonts, 0));
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        const litryn_live_native_policy native = {.fonts = fonts, .hyphenation = TEST_HYPHENATION};
        litryn_live_policy policy = litryn_live_default_policy();
        policy.native = &native;
        policy.editable = true;
        policy.document.baseline.font_family = "Tinos";
        policy.document.baseline.font_family_length = 5;
        litryn_live_session *session = NULL;
        CHECK(litryn_live_create(test_allocator_make(&memory), 919, &policy, source,
                                 sizeof(source) - 1, &session) == LITRYN_OK);
        CHECK(litryn_live_trust(session) == LITRYN_OK); /* Its calls run (LANGUAGE §9). */
        litryn_live_report report;
        CHECK(litryn_live_prepare(session, 919, 1, 1, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_snapshot snapshot;
        CHECK(litryn_live_snapshot_get(session, true, &snapshot) == LITRYN_OK);
        CHECK(litryn_live_adopt(session, 919, 1, 1, snapshot.publication) == LITRYN_OK);
        const size_t start = (size_t)(strstr(source, paragraph ? "Hello" : "world") - source);
        litryn_live_format_selection selected = {.target = {.epoch = 919, .revision = 1},
                                                 .source = {start, 5u,
                                                            LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
        litryn_authored_edit_selection revealed;
        litryn_live_edit_target target;
        CHECK(litryn_live_reveal(session, selected, &revealed, &target) == LITRYN_OK &&
              revealed.start == start && revealed.length == (5u));
        selected = (litryn_live_format_selection){.visual = true, .target = target};
        litryn_live_format_info info;
        litryn_live_update update;
        litryn_authored_edit_post_selection post;
        CHECK(style_selected(session, paragraph, selected, "missing", &info, &update, &post) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_live_get(session).revision == 1);
        /* A partial native range applies a paragraph style to its proved owner,
         * retaining the original five-character selection. Character styling
         * still changes only the selected word. Both run the allocation sweep. */
        const size_t before = memory.attempts;
        if (failure)
            memory.fail_on_attempt = before + failure;
        const litryn_result result =
            style_selected(session, paragraph, selected, "accent", &info, &update, &post);
        if (!failure)
            sites = memory.attempts - before;
        memory.fail_on_attempt = 0;
        if (result != LITRYN_OK)
        {
            CHECK(failure && result == LITRYN_ERROR_OUT_OF_MEMORY &&
                  litryn_live_get(session).revision == 1);
        }
        else
        {
            CHECK(info.set_on && update.committed && update.revision == 2 && post.length == 5);
            char actual[1024], expected[1024];
            size_t length = litryn_source_length(litryn_live_source(session));
            CHECK(length < sizeof(actual) && litryn_source_copy(litryn_live_source(session), 2, 0,
                                                                length, actual) == LITRYN_OK);
            actual[length] = 0;
            CHECK(snprintf(expected, sizeof(expected), "%.*s\\%s(accent){%s}%s", (int)start, source,
                           paragraph ? "block" : "format", paragraph ? "Hello world." : "world",
                           source + start + (paragraph ? 12 : 5)) > 0 &&
                  !strcmp(actual, expected));
            CHECK(style_selected(session, paragraph, selected, "accent", &info, &update, &post) ==
                  LITRYN_ERROR_REVISION_MISMATCH);
            CHECK(litryn_live_prepare(session, 919, 2, 2, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
        }
        litryn_live_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    litryn_font_opentype_destroy(fonts);
    CHECK(!fm.live_count && !fm.metadata_error);
    printf("PASS native named selection: exact graph/current range, stale/missing refusal, %zu "
           "allocation sites\n",
           sites);
    return true;
}

#define OVERSET_SIBLING \
    "Second line of an overset sibling. Second line of an overset sibling. Second line of an " \
    "overset sibling. Second line of an overset sibling. Second line of an overset sibling. " \
    "Second line of an overset sibling. Second line of an overset sibling. Second line of an " \
    "overset sibling. Second line of an overset sibling. Second line of an overset sibling. " \
    "Second line of an overset sibling. Second line of an overset sibling."

static bool native_paragraph_reference(void)
{
    /* `nested`: the body after applying `body`, where the paragraph shares its scope with a
     * sibling and gets its own scope inside it, closed before the line ending that ends it, as a
     * root paragraph's is; otherwise the reference is replaced. */
    const struct
    {
        const char *body;
        bool admitted;
        const char *nested;
    } cases[] = {
        {"\\block(accent){Hello world.}", true, NULL},
        {"\\echo{\\block(accent){Hello world.}}", true, NULL},
        /* The scope round the call is not its body's: the new one is written in the body. */
        {"\\block(accent){\\echo{Hello world.}}", true,
         "\\block(accent){\\echo{\\block(body){Hello world.}}}"},
        {"\\block(accent){Hello world.\n\nSecond.}", true,
         "\\block(accent){\\block(body){Hello world.}\n\nSecond.}"},
        {"\\block(accent){First.\n\nHello world.\n\nSecond.}", true,
         "\\block(accent){First.\n\n\\block(body){Hello world.}\n\nSecond.}"},
        {"\\block(accent){First.\n\nHello world.}", true,
         "\\block(accent){First.\n\n\\block(body){Hello world.}}"},
        /* A sibling overset past the frame keeps its bytes and style. */
        {"\\block(accent){Hello world.\n\n" OVERSET_SIBLING "}", true,
         "\\block(accent){\\block(body){Hello world.}\n\n" OVERSET_SIBLING "}"},
        {"\\block(accent){Hello world.\\blankline()}", false, NULL},
        /* A document command's use beside the text is the paragraph's too. */
        {"\\block(accent){Hello world.\\empty}", true, NULL}};

    test_allocator_state fm = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fm, &fonts, 0));
    for (size_t row = 0; row < sizeof(cases) / sizeof(*cases); ++row)
    {
        char source[2048], actual[2048], expected[2048];
        CHECK(
            snprintf(source, sizeof(source),
                     "\\style(basic,align:justify)\n"
                     "\\document(style:basic)\n"
                     "\\style(accent,font-size:18pt)\n"
                     "\\style(body,font-size:12pt)\n"
                     "\\page(p,width:8in,height:10in,bleed:0in){\n"
                     "  "
                     "\\frame(f,x:1in,y:1in,width:4in,height:1in,inset:0in,gutter:0in,columns:1)\n"
                     "}\n"
                     "\\story(s,through:[f]){\\block(composer:line){%s}}\n"
                     "\n"
                     "\\command(echo, takes: inline){ return doc.forward(body) }\n"
                     "\\command(empty){ return doc.content({}) }\n",
                     cases[row].body) > 0);
        test_allocator_state memory = {0};
        const litryn_live_native_policy native = {.fonts = fonts, .hyphenation = TEST_HYPHENATION};
        litryn_live_policy policy = litryn_live_default_policy();
        policy.native = &native;
        policy.editable = true;
        policy.document.baseline.font_family = "Tinos";
        policy.document.baseline.font_family_length = 5;
        litryn_live_session *session = NULL;
        CHECK(litryn_live_create(test_allocator_make(&memory), 929, &policy, source, strlen(source),
                                 &session) == LITRYN_OK);
        CHECK(litryn_live_trust(session) == LITRYN_OK); /* Its calls run (LANGUAGE §9). */
        litryn_live_report report;
        CHECK(litryn_live_prepare(session, 929, 1, 1, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_snapshot snapshot;
        CHECK(litryn_live_snapshot_get(session, true, &snapshot) == LITRYN_OK);
        CHECK(litryn_live_adopt(session, 929, 1, 1, snapshot.publication) == LITRYN_OK);
        const size_t start = (size_t)(strstr(source, "Hello world.") - source);
        litryn_live_format_selection selected = {.target = {.epoch = 929, .revision = 1},
                                                 .source = {start, 12,
                                                            LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
        litryn_authored_edit_selection revealed;
        litryn_live_edit_target target;
        CHECK(litryn_live_reveal(session, selected, &revealed, &target) == LITRYN_OK);
        selected = (litryn_live_format_selection){.visual = true, .target = target};
        litryn_live_format_info info;
        litryn_live_update update;
        litryn_authored_edit_post_selection post;
        CHECK(litryn_live_paragraph_style(session, selected, "accent", &info, &update, &post) ==
              LITRYN_OK);
        CHECK(!update.committed && litryn_live_get(session).revision == 1);
        if (info.set_on != cases[row].admitted)
            fprintf(stderr, "native paragraph reference row=%zu reason=%u\n", row, info.reason);
        CHECK(info.set_on == cases[row].admitted);
        CHECK(litryn_live_paragraph_style(session, selected, "body", &info, &update, &post) ==
              LITRYN_OK);
        CHECK(info.set_on == cases[row].admitted && update.committed == cases[row].admitted);
        const litryn_u64 revision = litryn_live_get(session).revision;
        const size_t length = litryn_source_length(litryn_live_source(session));
        CHECK(length < sizeof(actual));
        CHECK(litryn_source_copy(litryn_live_source(session), revision, 0, length, actual) ==
              LITRYN_OK);
        actual[length] = 0;
        if (cases[row].admitted)
        {
            const char *value = strstr(source, "\\block(accent") + 7;
            if (cases[row].nested)
            {
                const char *body = strstr(source, cases[row].body);
                CHECK(snprintf(expected, sizeof(expected), "%.*s%s%s", (int)(body - source), source,
                               cases[row].nested, body + strlen(cases[row].body)) > 0);
            }
            else
                CHECK(snprintf(expected, sizeof(expected), "%.*sbody%s", (int)(value - source),
                               source, value + 6) > 0);
            if (strcmp(actual, expected))
                fprintf(stderr, "paragraph reference row=%zu actual:\n%s\n", row, actual);
            CHECK(!strcmp(actual, expected) && revision == 2);
            const litryn_result prepared = litryn_live_prepare(session, 929, 2, 2, &report);
            if (prepared != LITRYN_OK || report.phase != LITRYN_LIVE_READY)
                fprintf(stderr,
                        "paragraph reference reprepare row=%zu result=%u phase=%u status=%u "
                        "layout=%zu\n",
                        row, prepared, report.phase, report.status, report.layout_phase);
            CHECK(prepared == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(litryn_live_paragraph_style(session, selected, "body", &info, &update, &post) ==
                  LITRYN_ERROR_REVISION_MISMATCH);
        }
        else
            CHECK(!strcmp(actual, source) && revision == 1);
        litryn_live_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    litryn_font_opentype_destroy(fonts);
    CHECK(!fm.live_count && !fm.metadata_error);
    puts("PASS paragraph reference: exact symbol/no-op, current native authority, inner "
         "forwarding, own scope inside a shared one or a call's body, empty/generated refusal");
    return true;
}

#undef OVERSET_SIBLING

#endif
