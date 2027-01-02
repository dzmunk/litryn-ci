/* Paragraphs in the native scene: composition, styles, lanes, spans, grids, keeps and insets. */
#ifndef LITRYN_NATIVE_SCENE_PARAGRAPH_CHECKS_H
#define LITRYN_NATIVE_SCENE_PARAGRAPH_CHECKS_H

/* A named composition resolves through the normal document validator and
 * must paint exactly like the same independently authored root configuration. */
static bool native_named_composition(litryn_font_opentype *fonts)
{
    fixture f[2];
    litryn_publishing_report graph[2];
    litryn_document_report document[2];
    litryn_native_presentation p[2] = {0};
    litryn_text_display_view display[2];
    for (unsigned named = 0; named < 2; ++named)
    {
        char text[2048];
        const char settings[] = "hyphenate:true,word-spacing:(min:90%,max:120%)";
        const int length = snprintf(
            text, sizeof(text),
            "\\style(basic, "
            "font-family:\"Tinos\",font-size:12pt,language:\"en-US\",align:"
            "justify%s%s)\n"
            "\\document(style: basic)\n"
            "\\style(body,font-weight:400%s%s%s)\n"
            "\\page(p,width:6in,height:8in,bleed:0in){\n"
            "  \\frame(f,x:1in,y:1in,width:2in,height:5in,inset:0in,gutter:0in,columns:1)\n"
            "}\n"
            "\\story(s,through:[f]){\\block(body,composer:line){Extraordinary "
            "typography preserves reproducible paragraph composition across native frames.}}\n"
            "\n",
            named ? "" : ",", named ? "" : settings, named ? "," : "", named ? settings : "", "");
        CHECK(length > 0 && (size_t)length < sizeof(text));
        CHECK(create(&f[named], text, 0));
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f[named].source,
                                                source_id, f[named].authored, NULL, NULL,
                                                &graph[named]) == LITRYN_OK &&
              graph[named].result);
        litryn_document_request request = document_request(&f[named]);
        request.document.publishing = graph[named].result;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &document[named]) ==
                  LITRYN_OK &&
              document[named].result);
        /* The document's settings are the story's; a named block's are its paragraphs'. */
        litryn_composition_spec policy;
        CHECK(litryn_document_composition(document[named].result, &policy) == LITRYN_OK &&
              (named || (policy.hyphenation && policy.optimized && policy.justify &&
                         LITRYN_RANGE_STRETCH(policy.word_spacing) == 20 &&
                         LITRYN_RANGE_SHRINK(policy.word_spacing) == 10)));
        const litryn_live_native_policy native = {.fonts = fonts,
                                                  .hyphenation = TEST_HYPHENATION,
                                                  .publishing = graph[named].result,
                                                  .direct_story = true};
        litryn_native_report report;
        CHECK(story_capture(litryn_allocator_system(), document[named].result, f[named].source,
                            f[named].syntax, f[named].authored, 91, &native,
                            (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000},
                            &p[named], &report) == LITRYN_OK &&
              !p[named].layout.overset);
        CHECK(litryn_text_display_get(litryn_render_frame_display(p[named].frame),
                                      &display[named]) == LITRYN_OK);
    }
    CHECK(display[0].line_count > 1 && display[0].line_count == display[1].line_count &&
          display[0].draw_count == display[1].draw_count);
    for (size_t i = 0; i < display[0].line_count; ++i)
    {
        const litryn_glyph_geometry_line a = litryn_text_display_line_at(&display[0], i),
                                         b = litryn_text_display_line_at(&display[1], i);
        CHECK(a.logical_start == b.logical_start && a.logical_length == b.logical_length &&
              a.baseline == b.baseline && a.logical_inline_advance == b.logical_inline_advance);
    }
    for (size_t i = 0; i < display[0].draw_count; ++i)
    {
        const litryn_glyph_geometry_glyph a = litryn_text_display_draw_at(&display[0], i).geometry,
                                          b = litryn_text_display_draw_at(&display[1], i).geometry;
        CHECK(a.glyph == b.glyph && a.face.value == b.face.value &&
              a.inline_origin == b.inline_origin && a.block_origin == b.block_origin &&
              a.horizontal_scale_numerator == b.horizontal_scale_numerator &&
              a.horizontal_scale_denominator == b.horizontal_scale_denominator);
    }
    for (unsigned i = 0; i < 2; ++i)
    {
        litryn_native_presentation_destroy(&p[i]);
        litryn_document_destroy(document[i].result);
        litryn_publishing_report_destroy(&graph[i]);
        destroy(&f[i]);
    }
    return true;
}

/* Exact independently specified Q31.32 leading/spacing, with cold and warm
 * native composition. The style reference changes real frame placement. */
static bool native_paragraph_styles(litryn_font_opentype *fonts)
{
    litryn_paragraph_reuse *reuse;
    CHECK(litryn_text_layout_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
    for (unsigned variant = 0; variant < 6; ++variant)
    {
        char text[2048];
        const int n = snprintf(
            text, sizeof(text),
            "\\style(basic, "
            "font-family:\"Tinos\",font-size:12pt,align:justify)\n"
            "\\document(style: basic)\n"
            "\\style(base,font-weight:400,leading:%s,space-before:3pt,space-after:7pt,composer:"
            "line)\n"
            "\\style(child,base:base,font-weight:400,space-before:0pt,space-after:0pt)\n"
            "\\page(p,width:6in,height:8in,bleed:0in){\n"
            "  \\frame(f,x:1in,y:1in,width:3in,height:5in,inset:0in,gutter:0in,columns:1)\n"
            "}\n"
            "\\story(s,through:[f]){\\block(%s){%s}}\n"
            "\n",
            variant == 3   ? "0.000000000001pt"
            : variant == 2 ? "1pt"
                           : "26pt",
            variant == 1 || variant == 4 ? "child" : "base",
            variant >= 4 ? "\\block(child){A\\newline()B}\n\n\\block(base){C\\newline()D}"
                         : "A\\newline()B\n\nC\\newline()D");
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        CHECK(create(&f, text, 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result);
        litryn_document_request request = document_request(&f);
        request.document.publishing = graph.result;
        litryn_document_report document;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &document) ==
                  LITRYN_OK &&
              document.result);
        for (unsigned pass = 0; pass < (variant == 3 ? 1u : 3u); ++pass)
        {
            const litryn_live_native_policy policy = {.fonts = fonts,
                                                      .hyphenation = TEST_HYPHENATION,
                                                      .publishing = graph.result,
                                                      .direct_story = true,
                                                      .reuse = pass ? reuse : NULL};
            litryn_native_presentation p = {0};
            litryn_native_report report;
            const litryn_result result = story_capture(
                litryn_allocator_system(), document.result, f.source, f.syntax, f.authored, 91,
                &policy, (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000}, &p,
                &report);
            if (variant == 3)
            {
                /* No leading at all: left out, as that option's problem. */
                CHECK(result == LITRYN_OK && p.frame && !p.layout.overset);
                litryn_native_presentation_destroy(&p);
                continue;
            }
            if (result != LITRYN_OK || p.layout.overset)
            {
                fprintf(
                    stderr,
                    "paragraph style variant %u pass %u result %d phase %u layout %u overset %d\n",
                    variant, pass, result, report.phase, report.layout.phase, p.layout.overset);
            }
            CHECK(result == LITRYN_OK && !p.layout.overset);
            litryn_text_display_view d;
            CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
                  d.line_count == 4);
            /* 26pt rounds to 1550960412. Its 10:3 minimum baseline split is
             * 1193046471 above + 357913941 below. 3pt/7pt round independently. */
            const litryn_layout_unit before = variant == 1 ? 0 : 178956971;
            const litryn_layout_unit after = variant == 1 ? 0 : 417566265;
            /* The first paragraph stands at its frame's top, which drops its before-space
             * (LANGUAGE §7) and its own extra leading: its baseline stands by the body text's
             * leading above it, ten thirteenths of 1.2em, 660764199 (LANGUAGE "Frame
             * alignment"). The second keeps its before-space. */
            const litryn_layout_unit rise = 1193046471 - 660764199;
            for (size_t i = 0; i < 4; ++i)
            {
                litryn_layout_unit top = LITRYN_LAYOUT_ONE_INCH - rise +
                                         (litryn_layout_unit)i * 1550960412 +
                                         (litryn_layout_unit)(i / 2) * (before + after);
                if (variant >= 4)
                    top = LITRYN_LAYOUT_ONE_INCH - rise + (litryn_layout_unit)i * 1550960412 +
                          (i >= 2 ? 178956971 : 0);
                if (variant == 2)
                {
                    CHECK(litryn_text_display_line_placed(&d, i)->block_end -
                              litryn_text_display_line_placed(&d, i)->block_start >
                          59652324);
                }
                else
                {
                    CHECK(litryn_text_display_line_placed(&d, i)->block_start == top &&
                          litryn_text_display_line_placed(&d, i)->baseline == top + 1193046471 &&
                          litryn_text_display_line_placed(&d, i)->block_end == top + 1550960412);
                }
            }
            /* Variants 4/5 have identical resolved text/metrics/flow despite different
             * source scopes (the outer \\block's style). Reuse must compare values, not
             * wrappers. */
            CHECK(pass != 1 || p.layout.reuse_hits == (variant == 5 ? 2u : 0u));
            CHECK(pass != 2 || p.layout.reuse_hits == 2);
            litryn_native_presentation_destroy(&p);
        }
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    litryn_text_layout_reuse_destroy(reuse);
    return true;
}

/* A rejected early frame must recompose at the actual wider destination,
 * with fresh native cells and exact cold/warm paint, under either composer. */
/* LANGUAGE §7 from source: a frame's top drops a paragraph's space-before, keeps it after
 * `break-before: page` and keeps a box's top inset; a boxed list whose item's space reaches its
 * column's end starts the next column, its marker with its item (a marker keeps with its item),
 * so its box opens there with its top inset and nothing else before it, as the box of a paragraph
 * whose first line does not fit below its space does. 3pt rounds to 178956971 and 6pt to
 * 357913941. */
static bool native_region_tops(litryn_font_opentype *fonts)
{
    static const char listed[] = "\\block(base){A\\newline()B\\newline()C\\newline()D}"
                                 "\n\n\\block(boxed){\\list{\\item{E}}}";
    static const char *const bodies[] = {"\\block(base){A}", "\\block(boxed){A}",
                                         "\\block(opener){A}", listed,
                                         "\\block(base){A\\newline()B\\newline()C\\newline()D}"
                                         "\n\n\\block(boxed){E}"};
    /* A line at its column's top stands by the body text's leading, its own 26pt's extra
     * dropped (LANGUAGE "Frame alignment"): 532282272 higher. */
    static const litryn_layout_unit tops[] = {-532282272, 357913941, 178956971, 357913941,
                                              357913941};
    for (size_t variant = 0; variant < sizeof(bodies) / sizeof(*bodies); ++variant)
    {
        char text[2048];
        const int n = snprintf(
            text, sizeof(text),
            "\\style(basic, "
            "font-family:\"Tinos\",font-size:12pt,align:justify)\n"
            "\\document(style: basic)\n"
            "\\style(base,font-weight:400,leading:26pt,space-before:3pt,space-after:0pt,"
            "composer:line)\n"
            "\\style(boxed,base:base,fill:black,inset:(top:6pt,right:0pt,bottom:0pt,left:0pt))\n"
            "\\style(opener,base:base,break-before:page)\n"
            "\\page(p,width:8in,height:8in,bleed:0in){\n"
            "  \\frame(f,x:1in,y:1in,width:6in,height:1.5in,inset:0in,gutter:0.5in,columns:2)\n"
            "}\n"
            "\\story(s,through:[f]){%s}\n"
            "\n",
            bodies[variant]);
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        CHECK(create(&f, text, 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result);
        litryn_document_request request = document_request(&f);
        request.document.publishing = graph.result;
        litryn_document_report document;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &document) ==
                  LITRYN_OK &&
              document.result);
        const litryn_live_native_policy policy = {.fonts = fonts,
                                                  .hyphenation = TEST_HYPHENATION,
                                                  .publishing = graph.result,
                                                  .direct_story = true};
        litryn_native_presentation p = {0};
        litryn_native_report report;
        const litryn_result result = story_capture(
            litryn_allocator_system(), document.result, f.source, f.syntax, f.authored, 91, &policy,
            (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000}, &p, &report);
        if (result != LITRYN_OK || p.layout.overset)
            fprintf(stderr, "region top variant %zu result %d phase %u layout %u\n", variant,
                    result, report.phase, report.layout.phase);
        CHECK(result == LITRYN_OK && !p.layout.overset);
        litryn_text_display_view d;
        CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
              d.line_count >= 1);
        const size_t last = d.line_count - 1;
        if (litryn_text_display_line_placed(&d, last)->block_start !=
            LITRYN_LAYOUT_ONE_INCH + tops[variant])
            fprintf(stderr, "region top variant %zu line %zu at %lld\n", variant, last,
                    (long long)litryn_text_display_line_placed(&d, last)->block_start);
        CHECK(litryn_text_display_line_placed(&d, last)->block_start ==
              LITRYN_LAYOUT_ONE_INCH + tops[variant]);
        if (variant >= 3)
        {
            /* A, B, C and D fill the first column; the item or the box stands in the second. */
            CHECK(litryn_text_display_line_placed(&d, 0)->block_start ==
                      LITRYN_LAYOUT_ONE_INCH + tops[0] &&
                  d.framed &&
                  litryn_text_display_line_box(&d, last).left >
                      litryn_text_display_line_box(&d, 0).left);
        }
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    return true;
}

/* `column-balance` (LANGUAGE §5) from source: six 18pt lines in a two-column frame 2in high
 * all stand in its first column, and with `column-balance:true` three in each, the second
 * column's first at the frame's top; without the frame holding the last line, nothing moves. */
static bool native_column_balance(litryn_font_opentype *fonts)
{
    for (unsigned variant = 0; variant < 3; ++variant)
    {
        char text[2048];
        const int n = snprintf(
            text, sizeof(text),
            "\\style(basic, "
            "font-family:\"Tinos\",font-size:12pt,align:start)\n"
            "\\document(style: basic)\n"
            "\\style(base,leading:18pt,space-before:0pt,space-after:0pt,composer:line)\n"
            "\\page(p,width:8in,height:8in,bleed:0in){\n"
            "  \\frame(f,x:1in,y:1in,width:6in,height:2in,inset:0in,gutter:0.5in,columns:2%s)\n"
            "%s"
            "}\n"
            "\\story(s,through:[f%s]){\\block(base){A\\newline()B\\newline()C\\newline()"
            "D\\newline()E\\newline()F%s}}\n"
            "\n",
            variant ? ",column-balance:true" : "",
            variant == 2 ? "  \\frame(g,x:1in,y:4in,width:6in,height:2in,columns:2)\n" : "",
            variant == 2 ? ",g" : "",
            variant == 2 ? "\\newline()G\\newline()H\\newline()I\\newline()J\\newline()K\\newline()"
                           "L\\newline()M\\newline()N\\newline()O\\newline()P\\newline()"
                           "Q\\newline()R\\newline()S\\newline()T\\newline()U\\newline()V"
                         : "");
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        CHECK(create(&f, text, 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result);
        litryn_document_request request = document_request(&f);
        request.document.publishing = graph.result;
        litryn_document_report document;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &document) ==
                  LITRYN_OK &&
              document.result);
        const litryn_live_native_policy policy = {.fonts = fonts,
                                                  .hyphenation = TEST_HYPHENATION,
                                                  .publishing = graph.result,
                                                  .direct_story = true};
        litryn_native_presentation p = {0};
        litryn_native_report report;
        const litryn_result result = story_capture(
            litryn_allocator_system(), document.result, f.source, f.syntax, f.authored, 91, &policy,
            (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000}, &p, &report);
        CHECK(result == LITRYN_OK && !p.layout.overset);
        litryn_text_display_view d;
        CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
              d.framed && d.line_count == (variant == 2 ? 22u : 6u));
        /* Each column's lines stand one pitch apart from the frame's top, the first by the
         * body text's leading above its baseline, its own 18pt's extra dropped (LANGUAGE "Frame
         * alignment"): ten thirteenths of 18pt less ten thirteenths of 14.4pt higher. */
        const litryn_layout_unit pitch = litryn_text_display_line_placed(&d, 1)->block_start -
                                         litryn_text_display_line_placed(&d, 0)->block_start;
        CHECK(litryn_text_display_line_placed(&d, 0)->block_start ==
                  LITRYN_LAYOUT_ONE_INCH - 165191050 &&
              pitch > 0);
        for (size_t i = 0; i < 6; ++i)
        {
            const size_t row = variant == 1 ? i % 3 : i;
            if (litryn_text_display_line_placed(&d, i)->block_start !=
                litryn_text_display_line_placed(&d, 0)->block_start +
                    (litryn_layout_unit)row * pitch)
                fprintf(stderr, "column balance variant %u line %zu at %lld\n", variant, i,
                        (long long)litryn_text_display_line_placed(&d, i)->block_start);
            CHECK(litryn_text_display_line_placed(&d, i)->block_start ==
                  litryn_text_display_line_placed(&d, 0)->block_start +
                      (litryn_layout_unit)row * pitch);
            CHECK((litryn_text_display_line_box(&d, i).left >
                   litryn_text_display_line_box(&d, 0).left) == (variant == 1 && i >= 3));
        }
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    return true;
}

/* `split: n` (LANGUAGE §4) from source: six 18pt lines split in two lanes of a 6in column,
 * half an inch apart, are 2.75in wide each, three lines in each lane from the frame's top; a
 * right-to-left paragraph's first lane is at the column's right. Line boxes are the lanes, as high
 * as the band, and each line's column box is the frame's; each line starts at its lane's edge. The
 * paragraph's box paints across the column, as high as the band. A list item's lanes each take
 * the item's indent, its marker beside the first lane's first line. A thread of frames whose
 * columns differ in width, lanes wider than the column and a drop cap each stand in, the paragraph
 * set plain; lanes out of range are refused at the value. */
static bool native_split_lanes(litryn_font_opentype *fonts)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    for (unsigned variant = 0; variant < 7; ++variant)
    {
        const bool rtl = variant == 1;
        char text[2048];
        const int n = snprintf(
            text, sizeof(text),
            "\\style(basic, "
            "font-family:\"Tinos\",font-size:12pt,align:start)\n"
            "\\document(style: basic)\n"
            "\\style(base,leading:18pt,space-before:0pt,space-after:0pt,composer:line,"
            "split:%s,split-gutter:0.5in%s)\n"
            "\\style(for: \\list, split: 2)\n"
            "\\page(p,width:8in,height:8in,bleed:0in){\n"
            "  \\frame(f,x:1in,y:1in,width:6in,height:2in,inset:0in)\n"
            "%s"
            "}\n"
            "\\story(s,through:[f%s]){\\block(base){%s%s}%s}\n"
            "\n",
            variant == 3   ? "16"
            : variant == 6 ? "4294967295"
                           : "2",
            variant == 4 ? ",drop-cap:2" : "",
            variant == 2 ? "  \\frame(g,x:1in,y:4in,width:5in,height:2in,inset:0in)\n" : "",
            variant == 2 ? ",g" : "", variant == 5 ? "\\list{\\item{" : "",
            rtl ? "\xd7\x90\\newline()\xd7\x91\\newline()\xd7\x92\\newline()\xd7\x93\\newline()"
                  "\xd7\x94\\newline()\xd7\x95"
                : "Alpha\\newline()B\\newline()C\\newline()D\\newline()E\\newline()F",
            variant == 5 ? "}}" : "");
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        if (variant == 6)
        {
            /* More lanes than a count holds: refused at the value. */
            CHECK(create(&f, text, 0));
            litryn_publishing_report graph;
            CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                    f.authored, NULL, NULL, &graph) == LITRYN_OK);
            graph_first_problem(&graph); /* The option is left out, its problem listed. */
            CHECK(!graph.result && graph.hint == LITRYN_PUBLISHING_HINT_SPLIT &&
                  !memcmp(text + graph.origin.start, "4294967295", 10) &&
                  graph.origin.length == 10);
            destroy(&f);
            continue;
        }
        if (variant >= 2 && variant <= 4)
        {
            /* Set as a plain paragraph, the problem listed at its text. */
            char plain[2048];
            const char *cut = strstr(text, "split:");
            CHECK(cut && strchr(cut, ','));
            snprintf(plain, sizeof(plain), "%.*s%s", (int)(cut - text), text, strchr(cut, ',') + 1);
            CHECK(stands_in_plain(fonts, text, plain,
                                  variant <= 3 ? LITRYN_PUBLISHING_HINT_SPLIT_COLUMNS
                                               : LITRYN_PUBLISHING_HINT_SPLIT_PARAGRAPH,
                                  "Alpha"));
            continue;
        }
        litryn_publishing_report graph;
        litryn_document_report document;
        litryn_native_presentation p;
        litryn_native_report report;
        litryn_result result;
        CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
        if (variant == 5)
        {
            /* The marker, then the item's six lines, three in each lane, each at its lane's start
             * plus the item's indent. */
            litryn_text_display_view d;
            CHECK(result == LITRYN_OK && !p.layout.overset &&
                  litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
                  d.framed && d.line_count == 7);
            const litryn_layout_unit lane = inch * 11 / 4,
                                     indent =
                                         litryn_text_display_line_placed(&d, 1)->inline_origin -
                                         inch;
            CHECK(indent > 0 &&
                  litryn_text_display_line_placed(&d, 0)->inline_origin <
                      litryn_text_display_line_placed(&d, 1)->inline_origin &&
                  litryn_text_display_line_placed(&d, 0)->block_start == inch);
            for (size_t i = 0; i < 6; ++i)
            {
                const litryn_layout_unit left =
                    inch + (litryn_layout_unit)(i / 3) * (lane + inch / 2);
                CHECK(litryn_text_display_line_placed(&d, i + 1)->block_start ==
                          inch + (litryn_layout_unit)(i % 3) * (inch / 4) &&
                      litryn_text_display_line_box(&d, i + 1).left == left &&
                      litryn_text_display_line_placed(&d, i + 1)->inline_origin == left + indent);
            }
            litryn_native_presentation_destroy(&p);
            litryn_document_destroy(document.result);
            litryn_document_report_release(&document);
            litryn_publishing_report_destroy(&graph);
            destroy(&f);
            continue;
        }
        CHECK(result == LITRYN_OK && !p.layout.overset);
        litryn_text_display_view d;
        CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
              d.framed && d.lanes && d.line_count == 6);
        const litryn_layout_unit pitch = inch / 4; /* 18pt. */
        const litryn_layout_unit lane = inch * 11 / 4;
        for (size_t i = 0; i < 6; ++i)
        {
            const size_t row = i % 3, which = i / 3;
            const litryn_layout_unit left =
                inch + (rtl ? 1 - (litryn_layout_unit)which : (litryn_layout_unit)which) *
                           (lane + inch / 2);
            if (litryn_text_display_line_placed(&d, i)->block_start !=
                    inch + (litryn_layout_unit)row * pitch ||
                litryn_text_display_line_box(&d, i).left != left)
                fprintf(stderr, "split lanes variant %u line %zu at %lld, %lld\n", variant, i,
                        (long long)litryn_text_display_line_placed(&d, i)->block_start,
                        (long long)litryn_text_display_line_box(&d, i).left);
            CHECK(litryn_text_display_line_placed(&d, i)->block_start ==
                  inch + (litryn_layout_unit)row * pitch);
            CHECK(litryn_text_display_line_box(&d, i).left == left &&
                  litryn_text_display_line_box(&d, i).right == left + lane &&
                  litryn_text_display_line_box(&d, i).top == inch &&
                  litryn_text_display_line_box(&d, i).bottom == inch + 3 * pitch);
            CHECK(litryn_text_display_line_column(&d, i).left == inch &&
                  litryn_text_display_line_column(&d, i).right == 7 * inch &&
                  litryn_text_display_line_column(&d, i).top == inch &&
                  litryn_text_display_line_column(&d, i).bottom == 3 * inch);
            /* Start-aligned: each line at its lane's start edge. */
            CHECK(
                rtl ? litryn_text_display_line_placed(&d, i)->inline_origin >= left &&
                          litryn_text_display_line_placed(&d, i)->inline_origin +
                                  litryn_text_display_line_placed(&d, i)->logical_inline_advance <=
                              left + lane
                    : litryn_text_display_line_placed(&d, i)->inline_origin == left);
        }
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    /* The paragraph's box across the column, from the band's top to its bottom. */
    static const char boxed[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n"
        "\\document(style: basic)\n"
        "\\style(base,leading:18pt,space-before:0pt,space-after:0pt,composer:line,split:2,"
        "split-gutter:0.5in,fill:(r:222,g:203,b:164),inset:0pt)\n"
        "\\page(p,width:8in,height:8in,bleed:0in){\n"
        "  \\frame(f,x:1in,y:1in,width:6in,height:2in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[f]){\\block(base){A\\newline()B\\newline()C\\newline()D\\newline()E}}"
        "\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, boxed, &svg, &publication, &graph, &f));
    if (scene_occurrences(&svg, "\" d=\"M 1.000000000 1.000000000 L 7.000000000 1.000000000 L "
                                "7.000000000 1.750000000 L 1.000000000 1.750000000 Z\"") != 1)
        fprintf(stderr, "%.*s\n", (int)svg.length, (const char *)svg.data);
    CHECK(scene_occurrences(&svg, "data-graphic=") == 1 &&
          scene_occurrences(&svg, "\" d=\"M 1.000000000 1.000000000 L 7.000000000 1.000000000 L "
                                  "7.000000000 1.750000000 L 1.000000000 1.750000000 Z\"") == 1);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    printf("PASS split lanes from source: lane boxes and origins, right to left, the box across "
           "the column, a list item's lanes, a paragraph that cannot take them set plain\n");
    return true;
}

/* Lanes in a table's cell (LANGUAGE "Where blocks stand"): they stand in the cell's content, a
 * 4in column less its 0.25in insets, two lanes 0.25in apart of 1.625in each from the content's
 * left, two lines in each from the row's top inset, and the row as deep as their band. A turned
 * cell's paragraph is not split: it stands in set plain. */
static bool native_split_in_table(litryn_font_opentype *fonts)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    for (unsigned turned = 0; turned < 2; ++turned)
    {
        char text[1024];
        const int n = snprintf(
            text, sizeof(text),
            "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
            "space-after:0pt,align:start)\n"
            "\\document(style: basic)\n"
            "\\style(two,split:2,split-gutter:0.25in)\n"
            "\\page(p,width:8in,height:8in,bleed:0in){\n"
            "  \\frame(f,x:1in,y:1in,width:6in,height:2in,inset:0in)\n"
            "}\n"
            "\\story(s,through:[f]){\\table(stroke:none,column-widths:[2in,4in],cell-inset:0.25in){"
            "\\row{A | \\cell(style:two%s){%s}}}"
            "\n\nAfter}\n",
            turned ? ",rotation:90deg" : "",
            turned ? "Alpha Beta" : "Alpha\\newline()Beta\\newline()Gamma\\newline()Delta");
        CHECK(n > 0 && (size_t)n < sizeof(text));
        if (turned)
        {
            /* A turned cell's paragraph is set plain, the problem listed at its text. */
            char plain[2048];
            const char *cut = strstr(text, "split:2,");
            CHECK(cut);
            snprintf(plain, sizeof(plain), "%.*s%s", (int)(cut - text), text,
                     cut + strlen("split:2,"));
            CHECK(stands_in_plain(fonts, text, plain, LITRYN_PUBLISHING_HINT_SPLIT_PARAGRAPH,
                                  "Alpha"));
            continue;
        }
        fixture f;
        litryn_publishing_report graph;
        litryn_document_report document;
        litryn_native_presentation p;
        litryn_native_report report;
        litryn_result result;
        CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
        {
            litryn_text_display_view d;
            CHECK(result == LITRYN_OK && !p.layout.overset &&
                  litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
                  d.framed && d.line_count == 6);
            const litryn_layout_unit lane = inch * 13 / 8, content = inch * 13 / 4;
            for (size_t i = 0; i < 4; ++i)
            {
                const litryn_layout_unit left =
                    content + (litryn_layout_unit)(i / 2) * (lane + inch / 4);
                CHECK(litryn_text_display_line_box(&d, i + 1).left == left &&
                      litryn_text_display_line_box(&d, i + 1).right == left + lane &&
                      litryn_text_display_line_placed(&d, i + 1)->inline_origin == left &&
                      litryn_text_display_line_placed(&d, i + 1)->block_start ==
                          inch * 5 / 4 + (litryn_layout_unit)(i % 2) * (inch / 4));
            }
            /* The next paragraph below the row: its band and bottom inset. */
            CHECK(litryn_text_display_line_placed(&d, 5)->block_start ==
                  inch * 5 / 4 + inch / 2 + inch / 4);
        }
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    fixture f;
    litryn_publishing_report graph;
    litryn_document_report document;
    litryn_native_presentation p;
    litryn_native_report report;
    litryn_result result;
    /* A band at its column's top, then a line in no lane: it starts below the band. */
    static const char after[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt,align:start)\n"
        "\\document(style: basic)\n"
        "\\style(two,split:2,split-gutter:0.25in)\n"
        "\\page(p,width:8in,height:8in,bleed:0in){\n"
        "  \\frame(f,x:1in,y:1in,width:6in,height:2in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[f]){\\block(two){A\\newline()B\\newline()C\\newline()D}\n\n"
        "After.}\n";
    CHECK(split_capture(fonts, after, &f, &graph, &document, &p, &report, &result));
    CHECK(result == LITRYN_OK && !p.layout.overset);
    litryn_text_display_view d;
    CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
          d.line_count == 5);
    const litryn_layout_unit quarter = LITRYN_LAYOUT_ONE_INCH / 4;
    static const int tops[] = {0, 1, 0, 1, 2};
    for (size_t i = 0; i < 5; ++i)
    {
        CHECK(litryn_text_display_line_placed(&d, i)->block_start ==
              LITRYN_LAYOUT_ONE_INCH + tops[i] * quarter);
    }
    litryn_native_presentation_destroy(&p);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    printf("PASS a table cell's lanes stand in its content, its row as deep as their band, a "
           "turned cell's paragraph set plain; a line after a band at its column's top "
           "starts below it\n");
    return true;
}

/* Lane widths that do not divide (`split`, LANGUAGE §4): the omitted gutter is 1 em of the
 * paragraph's own font size, 12pt or 24pt, and each lane is the column less it, over two, rounded
 * down. A three-column frame whose width does not divide puts its columns up to a unit apart: a
 * split paragraph running through all three keeps one lane width, its lanes inside each column,
 * from its left, or right to left from its right. */
static bool native_split_rounding(litryn_font_opentype *fonts)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    for (unsigned variant = 0; variant < 5; ++variant)
    {
        const bool columns = variant == 2 || variant == 3, rtl = variant == 3,
                   indented = variant == 4;
        char lines[1024] = "";
        for (size_t i = 0; i < (columns ? 24u : 6u); ++i)
        {
            strcat(lines, i ? "\\newline()" : "");
            strcat(lines, rtl ? "\xd7\x90" : "A");
        }
        char text[2048];
        const int n = snprintf(
            text, sizeof(text),
            "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n"
            "\\document(style: basic)\n"
            "\\style(base,leading:%s,space-before:0pt,space-after:0pt,composer:line,split:2%s)\n"
            "\\page(p,width:8in,height:8in,bleed:0in){\n"
            "  \\frame(f,x:1in,y:1in,width:6in,height:%s,inset:0in%s)\n"
            "}\n"
            "\\story(s,through:[f]){\\block(base){%s}}\n",
            variant == 1 ? "30pt" : "18pt",
            columns        ? ",split-gutter:0.1in"
            : variant == 1 ? ",font-size:24pt"
            : indented     ? ",split-gutter:0.5in,first-indent:0.25in,end-indent:0.25in"
                           : "",
            columns ? "1in" : "2in", columns ? ",gutter:0.25in,columns:3" : "", lines);
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        litryn_publishing_report graph;
        litryn_document_report document;
        litryn_native_presentation p;
        litryn_native_report report;
        litryn_result result;
        CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
        CHECK(result == LITRYN_OK && !p.layout.overset);
        litryn_text_display_view d;
        CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
              d.lanes && d.line_count == (columns ? 24u : 6u));
        if (indented)
        {
            /* Each lane is a column of 2.75in: its lines end a quarter inch short of it, and the
             * first line alone, in the first lane, starts a quarter inch in. */
            const litryn_layout_unit lane = inch * 11 / 4;
            for (size_t i = 0; i < 6; ++i)
            {
                const litryn_layout_unit left = inch + (i < 3 ? 0 : lane + inch / 2);
                CHECK(litryn_text_display_line_box(&d, i).left == left &&
                      litryn_text_display_line_box(&d, i).right == left + lane &&
                      litryn_text_display_line_placed(&d, i)->inline_origin ==
                          left + (i ? 0 : inch / 4));
            }
        }
        else if (!columns)
        {
            /* 12pt and 24pt are a sixth and a third of an inch, rounded to the nearest unit. */
            const litryn_layout_unit gutter = variant ? 1431655765 : 715827883;
            const litryn_layout_unit lane = (6 * inch - gutter) / 2;
            CHECK((6 * inch - gutter) % 2 != 0); /* It does not divide. */
            for (size_t i = 0; i < 6; ++i)
            {
                const litryn_layout_unit left = inch + (i < 3 ? 0 : lane + gutter);
                if (litryn_text_display_line_box(&d, i).left != left ||
                    litryn_text_display_line_box(&d, i).right != left + lane)
                    fprintf(stderr, "split rounding %u line %zu: %lld to %lld\n", variant, i,
                            (long long)litryn_text_display_line_box(&d, i).left,
                            (long long)litryn_text_display_line_box(&d, i).right);
                CHECK(litryn_text_display_line_box(&d, i).left == left &&
                      litryn_text_display_line_box(&d, i).right == left + lane &&
                      litryn_text_display_line_placed(&d, i)->block_start ==
                          litryn_text_display_line_placed(&d, i % 3)->block_start);
            }
        }
        else
        {
            const litryn_layout_unit lane = litryn_text_display_line_box(&d, 0).right -
                                            litryn_text_display_line_box(&d, 0).left;
            for (size_t i = 0; i < 24; ++i)
            {
                const litryn_line_box box = litryn_text_display_line_box(&d, i),
                                      column = litryn_text_display_line_column(&d, i);
                const bool first = (i % 8) < 4;
                CHECK(box.right - box.left == lane && box.left >= column.left &&
                      box.right <= column.right && column.frame == box.frame);
                const litryn_layout_unit gutter = 429496730; /* 0.1in, rounded. */
                CHECK(rtl ? box.right == column.right - (first ? 0 : lane + gutter)
                          : box.left == column.left + (first ? 0 : lane + gutter));
                if (i % 8)
                    CHECK(column.left == litryn_text_display_line_column(&d, i - 1).left);
                else if (i)
                    CHECK(column.left > litryn_text_display_line_column(&d, i - 1).right);
            }
        }
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    printf("PASS split lane rounding: a 1em gutter of the paragraph's own size, lanes rounded "
           "down, one lane width through columns a unit apart, left and right to left, a first "
           "indent on the first line in the first lane\n");
    return true;
}

/* `span` (LANGUAGE §4) from source: in a two-column frame 6in wide, its columns 2.75in half an
 * inch apart, a spanning title is one line across both columns at the frame's top, and the six
 * 18pt lines below it, the frame's last band, balance three and three (column-balance). Line boxes
 * are the regions: the span's the frame's width and the title's height, the columns' from its foot
 * to the frame's. The title's box paints across the span. In one-column frames, even of two
 * widths, a span is its column. a span past a count is refused at the value; in frames of
 * another column count, a split span and a spanning list item each stand in set without the span.
 */
static bool native_span_bands(litryn_font_opentype *fonts)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    for (unsigned variant = 0; variant < 6; ++variant)
    {
        char text[2048];
        const int n = snprintf(
            text, sizeof(text),
            "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n"
            "\\document(style: basic)\n"
            "\\style(base,leading:18pt,space-before:0pt,space-after:0pt,composer:line)\n"
            "\\style(wide,base:base,span:%s%s)\n"
            "\\style(for: \\list, span: all)\n"
            "\\page(p,width:8in,height:8in,bleed:0in){\n"
            "  \\frame(f,x:1in,y:1in,width:6in,height:2in,inset:0in,gutter:0.5in,columns:%s,"
            "column-balance:true)\n"
            "%s"
            "}\n"
            "\\story(s,through:[f%s]){%s\\block(wide){Title}\n\n\\block(base){A\\newline()"
            "B\\newline()"
            "C\\newline()D\\newline()E\\newline()F}%s}\n",
            variant == 2 ? "4294967295" : "all", variant == 4 ? ",split:2" : "",
            variant == 1 ? "1" : "2",
            variant == 3   ? "  \\frame(g,x:1in,y:4in,width:6in,height:2in,inset:0in,columns:3)\n"
            : variant == 1 ? "  \\frame(g,x:1in,y:4in,width:4in,height:2in,inset:0in)\n"
                           : "",
            variant == 1 || variant == 3 ? ",g" : "",
            variant == 5 ? "\\list{\\item{Item}}\n\n" : "", "");
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        if (variant == 2)
        {
            CHECK(create(&f, text, 0));
            litryn_publishing_report graph;
            CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                    f.authored, NULL, NULL, &graph) == LITRYN_OK);
            graph_first_problem(&graph); /* The option is left out, its problem listed. */
            CHECK(!graph.result && graph.hint == LITRYN_PUBLISHING_HINT_SPAN &&
                  !memcmp(text + graph.origin.start, "4294967295", 10) &&
                  graph.origin.length == 10);
            destroy(&f);
            continue;
        }
        if (variant >= 3)
        {
            /* Set without its span, the problem listed at its text. */
            const char *written = variant == 5 ? "\\style(for: \\list, span: all)\n" : ",span:all";
            char plain[2048];
            const char *cut = strstr(text, written);
            CHECK(cut);
            snprintf(plain, sizeof(plain), "%.*s%s", (int)(cut - text), text,
                     cut + strlen(written));
            CHECK(stands_in_plain(fonts, text, plain,
                                  variant == 3 ? LITRYN_PUBLISHING_HINT_SPAN_COLUMNS
                                               : LITRYN_PUBLISHING_HINT_SPAN_PARAGRAPH,
                                  variant == 5 ? "Item" : "Title"));
            continue;
        }
        litryn_publishing_report graph;
        litryn_document_report document;
        litryn_native_presentation p;
        litryn_native_report report;
        litryn_result result;
        CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
        CHECK(result == LITRYN_OK && !p.layout.overset);
        litryn_text_display_view d;
        CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
              d.framed && d.line_count == 7);
        const litryn_layout_unit pitch = inch / 4;
        if (variant == 1)
        {
            /* One column: the title is its first line, risen as below, the rest under it. */
            for (size_t i = 0; i < 7; ++i)
                CHECK(litryn_text_display_line_placed(&d, i)->block_start ==
                          inch - 165191050 + (litryn_layout_unit)i * pitch &&
                      litryn_text_display_line_box(&d, i).left == inch &&
                      litryn_text_display_line_box(&d, i).right == 7 * inch);
        }
        else
        {
            /* The title at the frame's top stands by the body text's leading above its
             * baseline, its own 18pt's extra dropped (LANGUAGE "Frame alignment"), `rise`
             * higher; the columns begin at its foot. */
            const litryn_layout_unit rise = 165191050, foot = inch + pitch - rise;
            CHECK(litryn_text_display_line_box(&d, 0).left == inch &&
                  litryn_text_display_line_box(&d, 0).right == 7 * inch &&
                  litryn_text_display_line_box(&d, 0).top == inch &&
                  litryn_text_display_line_box(&d, 0).bottom == foot &&
                  litryn_text_display_line_placed(&d, 0)->block_start == inch - rise);
            for (size_t i = 1; i < 7; ++i)
            {
                const size_t row = (i - 1) % 3, column = (i - 1) / 3;
                const litryn_layout_unit left = inch + (litryn_layout_unit)column * inch * 13 / 4;
                if (litryn_text_display_line_placed(&d, i)->block_start !=
                        foot + (litryn_layout_unit)row * pitch ||
                    litryn_text_display_line_box(&d, i).left != left)
                    fprintf(stderr, "span line %zu at %lld, %lld\n", i,
                            (long long)litryn_text_display_line_placed(&d, i)->block_start,
                            (long long)litryn_text_display_line_box(&d, i).left);
                CHECK(litryn_text_display_line_placed(&d, i)->block_start ==
                          foot + (litryn_layout_unit)row * pitch &&
                      litryn_text_display_line_box(&d, i).left == left &&
                      litryn_text_display_line_box(&d, i).right == left + inch * 11 / 4 &&
                      litryn_text_display_line_box(&d, i).top == foot &&
                      litryn_text_display_line_box(&d, i).bottom == 3 * inch);
            }
        }
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    static const char boxed[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n"
        "\\document(style: basic)\n"
        "\\style(base,leading:18pt,space-before:0pt,space-after:0pt,composer:line)\n"
        "\\style(wide,base:base,span:all,fill:(r:222,g:203,b:164),inset:0pt)\n"
        "\\page(p,width:8in,height:8in,bleed:0in){\n"
        "  \\frame(f,x:1in,y:1in,width:6in,height:2in,inset:0in,gutter:0.5in,columns:2)\n"
        "}\n"
        "\\story(s,through:[f]){\\block(wide){Title}\n\n\\block(base){A\\newline()B}}\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, boxed, &svg, &publication, &graph, &f));
    /* From the frame's top to the risen title's foot. */
    const char *rect = "\" d=\"M 1.000000000 1.000000000 L 7.000000000 1.000000000 L "
                       "7.000000000 1.211538462 L 1.000000000 1.211538462 Z\"";
    if (scene_occurrences(&svg, rect) != 1)
        fprintf(stderr, "%.*s\n", (int)svg.length, (const char *)svg.data);
    CHECK(scene_occurrences(&svg, "data-graphic=") == 1 && scene_occurrences(&svg, rect) == 1);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    printf("PASS span bands from source: a title across the columns, the band below balanced, "
           "region boxes, the box across the span, one-column frames, a paragraph that cannot "
           "span set without it\n");
    return true;
}

/* `span` in a three-column frame whose width does not divide, its columns up to a unit apart: a
 * spanning title is one line from the first column's left to the last column's right; a right-to-
 * left `span: 2` stands across the last two columns; a heading spans as any paragraph. A spanning
 * paragraph with a drop cap stands in set without its span. */
static bool native_span_edges(litryn_font_opentype *fonts)
{
    for (unsigned variant = 0; variant < 4; ++variant)
    {
        const bool rtl = variant == 1, heading = variant == 2, cap = variant == 3;
        char lines[1024] = "";
        for (size_t i = 0; i < 18; ++i)
        {
            strcat(lines, i ? "\\newline()" : "");
            strcat(lines, rtl ? "\xd7\x90" : "A");
        }
        const char *title =
            rtl ? "\xd7\x90\xd7\x91\xd7\x92 \xd7\x93\xd7\x94\xd7\x95 \xd7\x96\xd7\x97\xd7\x98 "
                  "\xd7\x99\xd7\x9b\xd7\x9c \xd7\x9e\xd7\xa0\xd7\xa1 \xd7\xa2\xd7\xa4\xd7\xa6 "
                  "\xd7\xa7\xd7\xa8\xd7\xa9 \xd7\x90\xd7\x91\xd7\x92 \xd7\x93\xd7\x94\xd7\x95"
                : "A spanning title of some words";
        char text[4096];
        const int n = snprintf(
            text, sizeof(text),
            "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n"
            "\\document(style: basic)\n"
            "\\style(base,leading:18pt,space-before:0pt,space-after:0pt,composer:line)\n"
            "\\style(wide,base:base,span:%s)\n"
            "\\style(for: \\heading, span: all, font-size: 12pt, leading: 18pt, space-before: 0pt, "
            "space-after: 0pt)\n"
            "\\page(p,width:8in,height:8in,bleed:0in){\n"
            "  \\frame(f,x:1in,y:1in,width:6in,height:2in,inset:0in,gutter:0.25in,columns:3)\n"
            "}\n"
            "\\story(s,through:[f]){%s%s%s\n\n\\block(base){%s}}\n",
            rtl   ? "2"
            : cap ? "all,drop-cap:2"
                  : "all",
            heading ? "\\heading{" : "\\block(wide){", title, "}", lines);
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        if (cap)
        {
            /* Set without its span, its drop cap kept. */
            char plain[4096];
            const char *cut = strstr(text, "span:all,");
            CHECK(cut);
            snprintf(plain, sizeof(plain), "%.*s%s", (int)(cut - text), text,
                     cut + strlen("span:all,"));
            CHECK(
                stands_in_plain(fonts, text, plain, LITRYN_PUBLISHING_HINT_SPAN_PARAGRAPH, title));
            continue;
        }
        litryn_publishing_report graph;
        litryn_document_report document;
        litryn_native_presentation p;
        litryn_native_report report;
        litryn_result result;
        CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
        {
            CHECK(result == LITRYN_OK && !p.layout.overset);
            litryn_text_display_view d;
            CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
                  d.framed);
            if (d.line_count != 19)
                fprintf(stderr, "span edges %u: %zu lines\n", variant, d.line_count);
            CHECK(d.line_count == 19);
            /* The columns, from the body's lines: seven, seven and four. */
            litryn_layout_unit lefts[3] = {0}, rights[3] = {0};
            size_t found = 0;
            for (size_t i = 1; i < 19; ++i)
            {
                size_t c = 0;
                while (c < found && lefts[c] != litryn_text_display_line_box(&d, i).left)
                    ++c;
                if (c == found)
                {
                    CHECK(found < 3);
                    lefts[found] = litryn_text_display_line_box(&d, i).left;
                    rights[found++] = litryn_text_display_line_box(&d, i).right;
                }
                CHECK(litryn_text_display_line_box(&d, i).top ==
                      litryn_text_display_line_box(&d, 0).bottom);
            }
            CHECK(found == 3 && lefts[0] < lefts[1] && lefts[1] < lefts[2]);
            const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
            CHECK(lefts[0] == inch && rights[2] <= 7 * inch && rights[2] >= 7 * inch - 2);
            const litryn_line_box box = litryn_text_display_line_box(&d, 0);
            if (box.left != lefts[rtl ? 1 : 0] || box.right != rights[2])
                fprintf(stderr, "span edges %u: title %lld to %lld\n", variant, (long long)box.left,
                        (long long)box.right);
            /* Risen at the frame's top by its own 18pt's extra leading (span bands above). */
            CHECK(box.left == lefts[rtl ? 1 : 0] && box.right == rights[2] && box.top == inch &&
                  litryn_text_display_line_placed(&d, 0)->block_start == inch - 165191050);
        }
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    printf("PASS span edges: a title over columns a unit apart, right to left across the last two "
           "columns, a spanning heading, a drop cap's paragraph set without its span\n");
    return true;
}

/* `span` and tables (LANGUAGE §4, §8): a cell's paragraph whose style spans and whose table does
 * not stands in set as its table spans, at the cell's paragraph; a table not spanning stands in a
 * band of columns, one above a spanning title closing the band at the table's height (a band
 * holding a table is not balanced) and one below it starting the next band of columns at the
 * title's foot. */
static bool native_span_tables(litryn_font_opentype *fonts)
{
    static const char refused[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n"
        "\\document(style: basic)\n"
        "\\style(wide,span:all)\n"
        "\\page(p,width:8in,height:8in,bleed:0in){\n"
        "  \\frame(f,x:1in,y:1in,width:6in,height:2in,inset:0in,gutter:0.5in,columns:2)\n"
        "}\n"
        "\\story(s,through:[f]){\\table(stroke:none){\\row{\\cell(style:wide){Alpha} | B}}}\n";
    char plain[sizeof(refused)];
    const char *cut = strstr(refused, "(style:wide)");
    snprintf(plain, sizeof(plain), "%.*s%s", (int)(cut - refused), refused,
             cut + strlen("(style:wide)"));
    CHECK(stands_in_plain(fonts, refused, plain, LITRYN_PUBLISHING_HINT_SPAN_PARAGRAPH, "Alpha"));
    fixture f;
    litryn_publishing_report graph;
    litryn_document_report document;
    litryn_native_presentation p;
    litryn_native_report report;
    litryn_result result;
    static const char around[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt,align:start)\n"
        "\\document(style: basic)\n"
        "\\style(wide,span:all)\n"
        "\\page(p,width:8in,height:8in,bleed:0in){\n"
        "  \\frame(f,x:1in,y:1in,width:6in,height:2in,inset:0in,gutter:0.5in,columns:2,"
        "column-balance:true)\n"
        "}\n"
        "\\story(s,through:[f]){\\table(stroke:none){\\row{A | B}}\n\n\\block(wide){Title}\n\n"
        "\\table(stroke:none){\\row{C | D}}}\n";
    CHECK(split_capture(fonts, around, &f, &graph, &document, &p, &report, &result));
    CHECK(result == LITRYN_OK && !p.layout.overset);
    litryn_text_display_view d;
    CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
          d.framed && d.line_count == 5);
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH, column = inch + inch * 11 / 4;
    for (size_t i = 0; i < 5; ++i)
        if (i != 2)
            CHECK(litryn_text_display_line_box(&d, i).left >= inch &&
                  litryn_text_display_line_box(&d, i).right <= column);
    /* A cell's text stands below its inset: both cells' lines level, at or below the top. */
    CHECK(litryn_text_display_line_placed(&d, 0)->block_start >= inch &&
          litryn_text_display_line_placed(&d, 1)->block_start ==
              litryn_text_display_line_placed(&d, 0)->block_start);
    CHECK(litryn_text_display_line_box(&d, 2).left == inch &&
          litryn_text_display_line_box(&d, 2).right == 7 * inch &&
          litryn_text_display_line_box(&d, 2).top ==
              litryn_text_display_line_placed(&d, 2)->block_start &&
          litryn_text_display_line_placed(&d, 2)->block_start > inch &&
          litryn_text_display_line_placed(&d, 3)->block_start >=
              litryn_text_display_line_box(&d, 2).bottom &&
          litryn_text_display_line_placed(&d, 3)->block_start -
                  litryn_text_display_line_box(&d, 2).bottom ==
              litryn_text_display_line_placed(&d, 0)->block_start - inch &&
          litryn_text_display_line_placed(&d, 4)->block_start ==
              litryn_text_display_line_placed(&d, 3)->block_start);
    litryn_native_presentation_destroy(&p);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    printf("PASS span and tables: a cell spanning otherwise set as its table spans; tables in the "
           "bands "
           "above and below a span\n");
    return true;
}

/* The baseline grid (`baseline-grid`, LANGUAGE §4) from source: a quarter-inch grid (18pt) in a
 * two-column frame from its top at 1in, lines of 15pt leading. Aligned lines' baselines stand on
 * grid lines, 18pt apart, an unaligned paragraph's at its own 15pt from where it starts; a grid
 * start of 6pt moves every grid line down by it; a spanning title and the band of columns below
 * it, a split paragraph's lanes, a drop cap's first line and the line after its cap on the grid,
 * the lines beside the cap at the cap's pitch; a table's cells keep their leading and the
 * paragraph after the table returns to the grid. Located refusals: a grid of 0pt and an alignment
 * of 1, at the value. */
/* An item whose body opens with a nested list (LANGUAGE §12: an item's body is blocks, and a
 * list may stand at a paragraph's start): each item's marker hangs at its own item's indent, a
 * quarter inch a level whatever its width, and all share the first line of the innermost item, one
 * baseline; the next items' markers stand where those of items opening with text do. Also two and
 * three deep, and with the item at the top of the next frame of its thread. */
static bool native_nested_list_first(litryn_font_opentype *fonts)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    static const char *const stories[] = {
        "\\list(kind: numbered){\\item{\\list(kind: numbered){\\item{inner}\\item{second}}}"
        "\\item{outer}}",
        "\\list(kind: numbered){\\item{\\list(kind: numbered){\\item{\\list(kind: numbered){"
        "\\item{deep}}}}}}",
        "Lead.\n\n\\list{\\item{\\list(kind: numbered){\\item{inner}\\item{second}}}\\item{outer}}",
        "Lead.\n\n\\list(kind: numbered, style: out){\\item{\\list(kind: numbered, style: inn){"
        "\\item{inner}\\item{second}}}\\item{outer}}",
        "Lead.\n\n\\list(kind: numbered, style: inn){\\item{inner}}",
    };
    litryn_layout_unit spaced = 0; /* Variant 3's inner first line, below `Lead.`. */
    for (size_t variant = 0; variant < 5; ++variant)
    {
        char text[1024];
        const int n = snprintf(text, sizeof(text),
                               "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n"
                               "\\style(for:\\list(kind:numbered),numbering:\"{n}.\")\n"
                               "\\style(out,space-before:30pt)\n\\style(inn,space-before:5pt)\n"
                               "\\document(style: basic)\n"
                               "\\page(p,width:6in,height:6in,bleed:0in){\n"
                               "  \\frame(a,x:1in,y:1in,width:3in,height:%s,inset:0in)\n"
                               "  \\frame(b,x:1in,y:3in,width:3in,height:2in,inset:0in)\n"
                               "}\n"
                               "\\story(s,through:[a,b]){%s}\n",
                               variant == 2 ? "0.25in" : "1.5in", stories[variant]);
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        litryn_publishing_report graph;
        litryn_document_report document;
        litryn_native_presentation p;
        litryn_native_report report;
        litryn_result result;
        CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
        if (result != LITRYN_OK)
            fprintf(stderr, "nested list variant %zu: %d hint %u\n", variant, (int)result,
                    (unsigned)report.hint);
        CHECK(result == LITRYN_OK && !p.layout.overset);
        litryn_text_display_view d;
        CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK);
        const size_t first = variant >= 2; /* After `Lead.`, alone in frame a in variant 2. */
        const size_t depth = variant == 1 ? 3 : variant == 4 ? 1 : 2;
        CHECK(d.line_count == (variant == 1 ? 4u : variant == 4 ? 3u : first + 7u));
        if (variant == 4)
        {
            /* Spaced lists: the item opening with a list, its markers with it, stands as an item
             * of the inner list's own would, its before-space the innermost item's alone. */
            CHECK(litryn_text_display_line_placed(&d, 1)->baseline ==
                      litryn_text_display_line_placed(&d, 2)->baseline &&
                  litryn_text_display_line_placed(&d, 2)->baseline -
                          litryn_text_display_line_placed(&d, 0)->baseline ==
                      spaced);
        }
        if (variant == 3)
        {
            spaced = litryn_text_display_line_placed(&d, 3)->baseline -
                     litryn_text_display_line_placed(&d, 0)->baseline;
        }
        /* The markers and the innermost item's first line: one baseline, a level a quarter
         * inch further in. */
        for (size_t k = 1; k <= depth; ++k)
        {
            CHECK(litryn_text_display_line_placed(&d, first + k)->baseline ==
                  litryn_text_display_line_placed(&d, first)->baseline);
        }
        for (size_t k = 1; k < depth; ++k)
        {
            /* A marker ends its gap before its item's indent, whatever its width. */
            const litryn_glyph_geometry_line m = litryn_text_display_line_at(&d, first + k);
            const litryn_glyph_geometry_line before =
                litryn_text_display_line_at(&d, first + k - 1);
            CHECK(m.inline_origin + m.logical_inline_advance -
                      (before.inline_origin + before.logical_inline_advance) ==
                  inch / 4);
        }
        if (variant != 1 && variant != 4)
        {
            /* The inner list's second marker and text, then the outer list's second item. */
            litryn_glyph_geometry_line l[7];
            for (size_t k = 0; k < 7; ++k)
            {
                l[k] = litryn_text_display_line_at(&d, first + k);
            }
            CHECK(l[3].baseline > l[2].baseline && l[3].baseline == l[4].baseline &&
                  l[5].baseline > l[4].baseline && l[5].baseline == l[6].baseline);
            CHECK(l[3].inline_origin == l[1].inline_origin &&
                  l[4].inline_origin == l[2].inline_origin &&
                  l[5].inline_origin + l[5].logical_inline_advance ==
                      l[0].inline_origin + l[0].logical_inline_advance);
            CHECK(l[6].inline_origin == inch + inch / 4);
        }
        if (variant == 2)
        {
            /* `Lead.` fills frame a: the item stands at frame b's top. */
            CHECK(litryn_text_display_line_placed(&d, 1)->baseline > 3 * inch &&
                  litryn_text_display_line_placed(&d, 1)->baseline < 3 * inch + inch / 4 &&
                  litryn_text_display_line_placed(&d, 0)->baseline < inch + inch / 4);
        }
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    printf("PASS an item opening with a nested list: each marker at its own item's indent, all "
           "on the inner item's first line, two and three deep, at a frame's top and spaced\n");
    return true;
}

/* An item's and a quote's indents are added to those they stand in (LANGUAGE "Indents"), whether a
 * \\block, the text's style or the document's set them: beside words half an inch in at both edges
 * an item's words stand a quarter inch further in, a nested item's another, each marker its gap
 * before its own item's, and a quote's a quarter inch further in at both edges. A \\block without
 * indents in such a document sets them all back to the column's edges. */
static bool native_indents_added(litryn_font_opentype *fonts)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
#define IN "start-indent: 0.5in, end-indent: 0.5in"

    static const struct
    {
        const char *document, *story, *open, *close;
        unsigned from; /* What the words stand at, in quarter inches. */
    } variants[] = {{"", "", "\\block(" IN "){", "}", 2},
                    {", " IN, "", "", "", 2},
                    {"", ", text-style: narrow", "", "", 2},
                    {", " IN, "", "\\block(start-indent: 0pt, end-indent: 0pt){", "}", 0}};

    for (size_t variant = 0; variant < sizeof(variants) / sizeof(*variants); ++variant)
    {
        char text[1024];
        const int n = snprintf(text, sizeof(text),
                               "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:end)\n"
                               "\\style(narrow, " IN ")\n"
                               "\\document(style: basic%s)\n"
                               "\\page(p,width:6in,height:6in,bleed:0in){\n"
                               "  \\frame(a,x:1in,y:1in,width:3in,height:4in,inset:0in)\n"
                               "}\n"
                               "\\story(s,through:[a]%s){%sWords.\n\n"
                               "\\list{\\item(align: start){One\\list{\\item{Two}}}}\n\n"
                               "\\block(align: start){Words.}\n\n"
                               "\\quote{Said.}\n\n\\quote(align: start){Said.}%s}\n",
                               variants[variant].document, variants[variant].story,
                               variants[variant].open, variants[variant].close);
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        litryn_publishing_report graph;
        litryn_document_report document;
        litryn_native_presentation p;
        litryn_native_report report;
        litryn_result result;
        CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
        CHECK(result == LITRYN_OK && !p.layout.overset);
        litryn_text_display_view d;
        CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK);

        /* The lines in order, a marker before its item's, and the edge each is placed by: how far
         * in from its column's, in quarter inches past the words', and a marker's gap. */
        static const struct
        {
            bool end, marker;
            unsigned in;
        } lines[] = {{true, false, 0},  {true, true, 1},   {false, false, 1}, {true, true, 2},
                     {false, false, 2}, {false, false, 0}, {true, false, 1},  {false, false, 1}};

        CHECK(d.line_count == sizeof(lines) / sizeof(*lines));
        for (size_t i = 0; i < d.line_count; ++i)
        {
            const litryn_glyph_geometry_line l = litryn_text_display_line_at(&d, i);
            const litryn_layout_unit in = (variants[variant].from + lines[i].in) * inch / 4;
            const litryn_layout_unit stands =
                lines[i].end ? l.inline_origin + l.logical_inline_advance : l.inline_origin;
            const litryn_layout_unit wants = lines[i].marker ? inch + in - inch / 12
                                             : lines[i].end  ? 4 * inch - in
                                                             : inch + in;
            if (stands - wants > 1 || wants - stands > 1)
            {
                fprintf(stderr, "indents added, variant %zu line %zu: %lld, not %lld\n", variant, i,
                        (long long)stands, (long long)wants);
            }
            CHECK(stands - wants <= 1 && wants - stands <= 1);
        }
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
#undef IN
    printf("PASS an item's and a quote's indents are added to a block's, the text's and the "
           "document's at both edges, each marker before its own item's\n");
    return true;
}

/* A marker ends its `marker-gap` before its item's text whatever the item's indent (LANGUAGE
 * "Lists"): in the indent, at the column's edge where the two are equal, outside the column where
 * the indent is less, down to none; also before a nested list's and a table's in an item. */
static bool native_marker_gaps(litryn_font_opentype *fonts)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;

    /* Each story's first marker, how far in its item stands and the gap, in points. */
    static const struct
    {
        const char *story;
        unsigned item, gap, markers;
    } cases[] = {{"\\list(start-indent: 12pt){\\item{One}}", 12, 6, 1},
                 {"\\list(start-indent: 6pt){\\item{One}}", 6, 6, 1},
                 {"\\list(start-indent: 3pt, marker-gap: 9pt){\\item{One}}", 3, 9, 1},
                 {"\\list(start-indent: 0pt){\\item{One}}", 0, 6, 1},
                 {"\\list(start-indent: 0pt, marker-gap: 0pt){\\item{One}}", 0, 0, 1},
                 {"\\list(start-indent: 0pt){\\item{\\list{\\item{One}}}}", 0, 6, 2},
                 {"\\list(start-indent: 0pt){\\item{\\table{\\row{One | Two}}}}", 0, 6, 1}};

    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        char text[512];
        const int n = snprintf(text, sizeof(text),
                               "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n"
                               "\\document(style: basic)\n"
                               "\\page(p,width:6in,height:6in,bleed:0in){\n"
                               "  \\frame(a,x:1in,y:1in,width:3in,height:4in,inset:0in)\n"
                               "}\n"
                               "\\story(s,through:[a]){%s}\n",
                               cases[k].story);
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        litryn_publishing_report graph;
        litryn_document_report document;
        litryn_native_presentation p;
        litryn_native_report report;
        litryn_result result;
        CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
        CHECK(result == LITRYN_OK && !p.layout.overset);
        litryn_text_display_view d;
        CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK);
        CHECK(d.line_count > cases[k].markers);
        const litryn_glyph_geometry_line marker = litryn_text_display_line_at(&d, 0);
        const litryn_layout_unit wants =
            inch +
            ((litryn_layout_unit)cases[k].item - (litryn_layout_unit)cases[k].gap) * inch / 72;
        const litryn_layout_unit ends = marker.inline_origin + marker.logical_inline_advance;
        CHECK(ends - wants <= 1 && wants - ends <= 1);
        CHECK(litryn_text_display_line_placed(&d, cases[k].markers)->baseline == marker.baseline);
        CHECK(cases[k].markers > 1 || litryn_text_display_line_at(&d, 1).inline_origin >=
                                          inch + (litryn_layout_unit)cases[k].item * inch / 72 - 1);
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    printf("PASS a marker ends its gap before its item's text, outside the column where the "
           "item's indent is less\n");
    return true;
}

/* The markers of one line, of items that open with a list, never stand over one another (LANGUAGE
 * "Lists"): one that the next would stand over ends its own `marker-gap` before it, from the
 * innermost outwards, left of the column too; where they stand apart each ends where it does
 * alone. An object that hangs on such a line stands at the column's edge as before. */
static bool native_markers_apart(litryn_font_opentype *fonts)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
#define NUMBERED(options) "\\list(kind: numbered" options "){\\item{"
#define ENDED "}\\item{Next}}"

    /* Each story's markers from the outermost on, after its objects: in points where one ends alone
     * and its gap, and how many of them are moved. The levels stand 18 points further in each. */
    static const struct
    {
        const char *story;
        size_t objects, markers, moved;
        int ends[3], gaps[3];
    } cases[] = {
        {NUMBERED("") NUMBERED("") "One" ENDED ENDED, 0, 2, 0, {12, 30}, {6, 6}},
        {NUMBERED(", numbering: \"{n}\", marker-gap: 3pt")
             NUMBERED(", numbering: \"{n}.1\", start: 20, marker-gap: 9pt") "One" ENDED ENDED,
         0,
         2,
         1,
         {15, 27},
         {3, 9}},
        {NUMBERED(", numbering: \"{n}\", marker-gap: 3pt")
             NUMBERED(", numbering: \"{n}\", marker-gap: 5pt") NUMBERED(
                 ", numbering: \"{n}.1\", start: 100, marker-gap: 9pt") "One" ENDED ENDED ENDED,
         0,
         3,
         2,
         {15, 31, 45},
         {3, 5, 9}},
        {NUMBERED(", numbering: \"{n}\", marker-gap: 9pt")
             NUMBERED(", numbering: \"{n}\", marker-gap: 5pt") NUMBERED(
                 ", numbering: \"{n}.1\", start: 20, marker-gap: 9pt") "One" ENDED ENDED ENDED,
         0,
         3,
         1,
         {9, 31, 45},
         {9, 5, 9}},
        {"\\figure(anchor: outside){\\rectangle(width: 0.3in, height: 0.2in)}\n\n"
         "\\list(start-indent: 0pt){\\item{One}}",
         1,
         1,
         0,
         {-6},
         {6}},
    };

#undef NUMBERED
#undef ENDED

    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        char text[1024];
        const int n = snprintf(text, sizeof(text),
                               "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n"
                               "\\document(style: basic)\n"
                               "\\page(p,width:6in,height:6in,bleed:0in){\n"
                               "  \\frame(a,x:1in,y:1in,width:3in,height:4in,inset:0in)\n"
                               "}\n"
                               "\\story(s,through:[a]){%s}\n",
                               cases[k].story);
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        litryn_publishing_report graph;
        litryn_document_report document;
        litryn_native_presentation p;
        litryn_native_report report;
        litryn_result result;
        CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
        CHECK(result == LITRYN_OK && !p.layout.overset);
        litryn_text_display_view d;
        CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK);
        const size_t text_line = cases[k].objects + cases[k].markers;
        CHECK(d.line_count > text_line);
        for (size_t o = 0; o < cases[k].objects; ++o)
        {
            const litryn_layout_unit at = litryn_text_display_line_at(&d, o).inline_origin;
            CHECK(at >= inch && at <= inch + 1);
        }
        litryn_layout_unit next = INT64_MAX;
        size_t moved = 0;
        for (size_t m = cases[k].markers; m-- > 0;)
        {
            const litryn_glyph_geometry_line marker =
                litryn_text_display_line_at(&d, cases[k].objects + m);
            const litryn_layout_unit ends = marker.inline_origin + marker.logical_inline_advance;
            const litryn_layout_unit alone = inch + cases[k].ends[m] * inch / 72;
            const bool over = alone > next;
            const litryn_layout_unit wants = over ? next - cases[k].gaps[m] * inch / 72 : alone;
            CHECK(ends - wants <= 1 && wants - ends <= 1);
            CHECK(marker.baseline == litryn_text_display_line_at(&d, text_line).baseline);
            moved += over;
            next = marker.inline_origin;
        }
        CHECK(moved == cases[k].moved);
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    printf("PASS of the markers on one line, one that the next would stand over ends its gap "
           "before it\n");
    return true;
}

/* A list's marker stands on its item's first line's baseline whatever that line's height (LANGUAGE
 * §12): items opening with larger text and with an object taller than the text, in a list, opening
 * with a nested one, in a table's cell and at the top of the thread's next frame; in a flow that
 * keeps no lines and, a wrap standing below the text, in one that does. */
static bool native_item_baselines(litryn_font_opentype *fonts)
{
    static const char *const tall[] = {"\\format(font-size:40pt){Big} words",
                                       "\\group(width:5mm,height:20mm,anchor:inline){\\sq} words"};

    static const struct
    {
        const char *before, *after, *height;
        size_t first, depth;
    } places[] = {
        {"\\list{\\item{", "}\\item{plain}}", "3in", 0, 1},
        {"\\list(kind:numbered){\\item{\\list(kind:numbered){\\item{", "}}}\\item{plain}}", "3in",
         0, 2},
        {"\\table{\\row{\\cell{\\list{\\item{", "}\\item{plain}}} | x}}", "3in", 0, 1},
        {"Lead.\n\n\\list{\\item{", "}\\item{plain}}", "0.25in", 1, 1},
    };

    for (size_t k = 0; k < 2 * 2 * sizeof(places) / sizeof(places[0]); ++k)
    {
        const size_t place = k / 4;
        const bool object = k / 2 % 2;
        const bool wrap = k & 1;
        char text[1024];
        const int n = snprintf(
            text, sizeof(text),
            "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n"
            "\\document(style:basic)\n"
            "\\artwork(sq){\\rectangle(x:0mm,y:0mm,width:5mm,height:20mm,fill:(r:9,g:9,b:9))}\n"
            "\\page(p,width:6in,height:9in,bleed:0in){\n"
            "  \\frame(a,x:1in,y:1in,width:4in,height:%s,inset:0in)\n"
            "  \\frame(b,x:1in,y:4.5in,width:4in,height:4in,inset:0in)\n%s"
            "}\n"
            "\\story(s,through:[a,b]){%s%s%s}\n",
            places[place].height,
            wrap ? "  \\rectangle(x:1in,y:8.2in,width:1in,height:0.2in,fill:(r:9,g:9,b:9),"
                   "wrap:bounds)\n"
                 : "",
            places[place].before, tall[object], places[place].after);
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        litryn_publishing_report graph;
        litryn_document_report document;
        litryn_native_presentation p;
        litryn_native_report report;
        litryn_result result;
        CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
        if (result != LITRYN_OK)
            fprintf(stderr, "item baselines %zu: %d hint %u\n", k, (int)result,
                    (unsigned)report.hint);
        CHECK(result == LITRYN_OK && !p.layout.overset);
        litryn_text_display_view d;
        CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK);
        const size_t first = places[place].first, set = first + places[place].depth;
        CHECK(d.line_count >= set + 3);
        /* The markers, then the item's first line, which larger text and a tall object make far
         * taller than their strut, that of the item's own size; then the second item's marker, as
         * far in as the first's, and its line, below it. */
        const litryn_glyph_geometry_line line = litryn_text_display_line_at(&d, set);
        for (size_t i = first; i < set; ++i)
        {
            const litryn_glyph_geometry_line marker = litryn_text_display_line_at(&d, i);
            CHECK(marker.baseline == line.baseline && marker.page == line.page);
            CHECK(marker.block_end - marker.block_start < (line.block_end - line.block_start) / 2 &&
                  marker.block_start > line.block_start);
        }
        const litryn_glyph_geometry_line next = litryn_text_display_line_at(&d, set + 1);
        const litryn_glyph_geometry_line plain = litryn_text_display_line_at(&d, set + 2);
        CHECK(next.baseline == plain.baseline && next.block_start >= line.block_end &&
              next.block_end - next.block_start == plain.block_end - plain.block_start &&
              next.inline_origin == litryn_text_display_line_at(&d, first).inline_origin);
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS a list's marker stands on its item's first baseline: larger text and tall objects, "
         "nested, in a cell, at a frame's top, beside a wrap");
    return true;
}

/* A list's marker takes no extent (LANGUAGE §12): an item whose text is lower than its marker, the
 * last a column holds, stands there where its text alone fits. The marker's line then reaches below
 * the column, and its cell to hit stops at the column's foot; both stand in the next frame where
 * the text does not fit. */
static bool native_marker_below_its_column(litryn_font_opentype *fonts)
{
    static const struct
    {
        const char *before, *after;
        size_t depth;
    } items[] = {{"\\list{\\item{", "}}", 1}, {"\\list{\\item{\\list{\\item{", "}}}}", 2}};

    enum
    {
        ROOMY,
        TEXT_FITS,
        NEITHER,
        HEIGHTS
    };

    for (size_t k = 0; k < sizeof(items) / sizeof(items[0]); ++k)
    {
        double height = 3;
        for (size_t h = 0; h < HEIGHTS; ++h)
        {
            char text[1024];
            const int n =
                snprintf(text, sizeof(text),
                         "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n"
                         "\\document(style:basic)\n"
                         "\\page(p,width:6in,height:9in,bleed:0in){\n"
                         "  \\frame(a,x:1in,y:1in,width:4in,height:%.6fin,inset:0in)\n"
                         "  \\frame(b,x:1in,y:4.5in,width:4in,height:4in,inset:0in)\n"
                         "}\n"
                         "\\story(s,through:[a,b]){Lead.\n\n%s\\format(font-size:6pt){low}%s}\n",
                         height, items[k].before, items[k].after);
            CHECK(n > 0 && (size_t)n < sizeof(text));
            fixture f;
            litryn_publishing_report graph;
            litryn_document_report document;
            litryn_native_presentation p;
            litryn_native_report report;
            litryn_result result;
            CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
            if (result != LITRYN_OK)
                fprintf(stderr, "marker below its column %zu, %zu: %d in phase %u\n", k, h,
                        (int)result, (unsigned)report.phase);
            CHECK(result == LITRYN_OK && !p.layout.overset);
            litryn_text_display_view d;
            CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK);
            const size_t set = 1 + items[k].depth;
            CHECK(d.line_count == set + 1);
            const litryn_line_box lead = litryn_text_display_line_box(&d, 0);
            const litryn_line_box column = litryn_text_display_line_box(&d, set);
            const litryn_glyph_geometry_line line = litryn_text_display_line_at(&d, set);
            CHECK(line.block_end <= column.bottom &&
                  (column.frame == lead.frame) == (h != NEITHER));
            litryn_layout_unit lowest = 0;
            for (size_t i = 1; i < set; ++i)
            {
                const litryn_glyph_geometry_line marker = litryn_text_display_line_at(&d, i);
                CHECK(marker.baseline == line.baseline && marker.block_end > line.block_end &&
                      litryn_text_display_line_box(&d, i).frame == column.frame &&
                      (marker.block_end > column.bottom) == (h == TEXT_FITS));
                lowest = marker.block_end;
            }
            litryn_inspection_view view;
            litryn_inspection_work work;
            CHECK(litryn_native_inspection_get(p.inspection, &view, &work) == LITRYN_OK);
            size_t cells = 0;
            for (size_t i = 0; i < view.region_count; ++i)
            {
                litryn_inspection_region r;
                CHECK(litryn_native_inspection_region(p.inspection, i, &r) == LITRYN_OK);
                if (r.kind == LITRYN_INSPECTION_CELL && r.line && r.line < set)
                {
                    CHECK(r.bottom == (h == TEXT_FITS ? column.bottom : lowest));
                    ++cells;
                }
            }
            CHECK(cells);
            /* Between the ends of the text's line and its marker's; then above the text's. */
            const double inch = (double)LITRYN_LAYOUT_ONE_INCH;
            const double low = (double)(line.block_end - lead.top) / inch;
            const double high = (double)(lowest - lead.top) / inch;
            height = h == ROOMY ? (low + high) / 2 : height - (high - low);
            litryn_native_presentation_destroy(&p);
            litryn_document_destroy(document.result);
            litryn_document_report_release(&document);
            litryn_publishing_report_destroy(&graph);
            destroy(&f);
        }
    }
    printf("PASS an item of text lower than its marker ends a column that holds the text alone\n");
    return true;
}

static bool native_baseline_grid(litryn_font_opentype *fonts)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH, step = inch / 4;
    for (unsigned variant = 0; variant < 8; ++variant)
    {
        static const char *const stories[] = {
            "\\block(base){A\\newline()B\\newline()C}\n\n\\block(plain){D\\newline()E}\n\n"
            "\\block(base){F\\newline()G}",
            "\\block(base){A\\newline()B\\newline()C}\n\n\\block(plain){D\\newline()E}\n\n"
            "\\block(base){F\\newline()G}",
            "\\block(wide){Title}\n\n\\block(base){A\\newline()B\\newline()C\\newline()D}",
            "\\block(plain){Lead}\n\n\\block(two){A\\newline()B\\newline()C\\newline()D}",
            "\\block(plain){Lead}\n\n\\block(cap){Water and wind\\newline()and weed\\newline()and "
            "mud\\newline()and more}",
            "\\block(plain){Lead}\n\n\\table(stroke:none){\\row{A | B}}\n\n\\block(base){After}",
            "\\block(base){A}",
            "\\block(base){A}"};
        char text[2048];
        const int n = snprintf(
            text, sizeof(text),
            "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n"
            "\\document(style: basic, baseline-grid: %s%s)\n"
            "\\style(plain,leading:15pt,space-before:0pt,space-after:0pt,composer:line)\n"
            "\\style(base,base:plain,baseline-grid-align:%s)\n"
            "\\style(wide,base:base,span:all,leading:15pt)\n"
            "\\style(two,base:base,split:2)\n"
            "\\style(cap,base:base,drop-cap:2)\n"
            "\\page(p,width:8in,height:8in,bleed:0in){\n"
            "  \\frame(f,x:1in,y:1in,width:6in,height:3in,inset:0in,gutter:0.5in,columns:2)\n"
            "}\n"
            "\\story(s,through:[f]){%s}\n",
            variant == 6 ? "0pt" : "18pt", variant == 1 ? ", baseline-grid-start: 6pt" : "",
            variant == 7 ? "1" : "true", stories[variant]);
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        if (variant >= 6)
        {
            CHECK(create(&f, text, 0));
            litryn_publishing_report graph;
            const char *value = variant == 6 ? "0pt" : "baseline-grid-align:1";
            const size_t at =
                (size_t)(strstr(text, value) - text) + (variant == 7 ? strlen(value) - 1 : 0);
            CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                    f.authored, NULL, NULL, &graph) == LITRYN_OK);
            graph_first_problem(&graph); /* The option is left out, its problem listed. */
            CHECK(!graph.result && graph.hint == LITRYN_PUBLISHING_HINT_BASELINE_GRID &&
                  graph.origin.start == at);
            destroy(&f);
            continue;
        }
        litryn_publishing_report graph;
        litryn_document_report document;
        litryn_native_presentation p;
        litryn_native_report report;
        litryn_result result;
        CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
        if (result != LITRYN_OK)
            fprintf(stderr, "grid variant %u: %d hint %u\n", variant, (int)result,
                    (unsigned)report.hint);
        CHECK(result == LITRYN_OK && !p.layout.overset);
        litryn_text_display_view d;
        CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK);
        const litryn_layout_unit start = variant == 1 ? inch / 12 : 0;
        /* Whether line i's baseline is on the grid. */
#define ON_GRID(i) ((litryn_text_display_line_placed(&d, i)->baseline - inch - start) % step == 0)
        const litryn_layout_unit pitch = (inch * 15 + 36) / 72; /* 15pt, rounded once. */
        if (variant <= 1)
        {
            CHECK(d.line_count == 7);
            for (size_t i = 0; i < 7; ++i)
            {
                if (i == 3 || i == 4)
                    continue;
                if (!ON_GRID(i))
                    fprintf(stderr, "grid variant %u line %zu: baseline %lld\n", variant, i,
                            (long long)litryn_text_display_line_placed(&d, i)->baseline);
                CHECK(ON_GRID(i));
            }
            CHECK(litryn_text_display_line_placed(&d, 1)->baseline -
                          litryn_text_display_line_placed(&d, 0)->baseline ==
                      step &&
                  litryn_text_display_line_placed(&d, 2)->baseline -
                          litryn_text_display_line_placed(&d, 1)->baseline ==
                      step &&
                  litryn_text_display_line_placed(&d, 4)->baseline -
                          litryn_text_display_line_placed(&d, 3)->baseline ==
                      pitch &&
                  litryn_text_display_line_placed(&d, 6)->baseline -
                          litryn_text_display_line_placed(&d, 5)->baseline ==
                      step);
            CHECK(litryn_text_display_line_placed(&d, 3)->baseline -
                      litryn_text_display_line_placed(&d, 2)->baseline ==
                  pitch);
        }
        else if (variant == 2)
        {
            /* The title across both columns, then four lines in the first column. */
            CHECK(d.line_count == 5);
            for (size_t i = 0; i < 5; ++i)
                CHECK(ON_GRID(i) && litryn_text_display_line_box(&d, i).left == inch);
            CHECK(litryn_text_display_line_box(&d, 0).right == 7 * inch);
        }
        else if (variant == 3)
        {
            /* Lanes two and two, each lane's first line on the grid, the next at the leading. */
            CHECK(d.line_count == 5);
            CHECK(ON_GRID(1) && ON_GRID(3) &&
                  litryn_text_display_line_placed(&d, 1)->baseline ==
                      litryn_text_display_line_placed(&d, 3)->baseline &&
                  litryn_text_display_line_placed(&d, 2)->baseline -
                          litryn_text_display_line_placed(&d, 1)->baseline ==
                      pitch);
        }
        else if (variant == 4)
        {
            /* The cap's first line on the grid, the second at the pitch, the third on it again. */
            CHECK(d.line_count == 5);
            CHECK(ON_GRID(1) && ON_GRID(3) && ON_GRID(4) &&
                  litryn_text_display_line_placed(&d, 2)->baseline -
                          litryn_text_display_line_placed(&d, 1)->baseline ==
                      pitch &&
                  litryn_text_display_line_placed(&d, 3)->baseline >
                      litryn_text_display_line_placed(&d, 2)->baseline);
        }
        else
        {
            /* The cells' lines level; the paragraph after the table on the grid. */
            CHECK(d.line_count == 4 &&
                  litryn_text_display_line_placed(&d, 1)->baseline ==
                      litryn_text_display_line_placed(&d, 2)->baseline &&
                  ON_GRID(3));
        }
#undef ON_GRID
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    printf("PASS baseline grid from source: aligned lines on the grid and unaligned ones at their "
           "leading, a grid start, a span band, lanes, a drop cap, a table, located refusals\n");
    return true;
}

/* Paragraph properties inherit (LANGUAGE §6, resolution step 4): the document style's
 * first-indent reaches a plain paragraph, not a heading, whose built-in look sets none, though its
 * `for: \heading` style may; a block's leading reaches a heading inside it, whose `for:
 * \heading` style sets none, while a heading's own leading wins; a paragraph's own style still
 * overrides the document's. */
static bool native_paragraph_inheritance(litryn_font_opentype *fonts)
{
    static const char text[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start,"
        "first-indent:0.5in,space-before:0pt,space-after:0pt,composer:line)\n"
        "\\document(style: basic)\n"
        "\\style(for: \\heading(level: 2), leading: 20pt, first-indent: 0.5in)\n"
        "\\style(roomy,leading:40pt)\n"
        "\\style(flush,first-indent:0in)\n"
        "\\page(p,width:8in,height:8in,bleed:0in){\n"
        "  \\frame(f,x:1in,y:1in,width:6in,height:6in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[f]){Plain\n\n\\block(roomy){\\heading{Head}\n\nBody\n\nMore}\n\n"
        "\\block(flush){Flush}\n\n\\heading(level: 2){Second}}\n";
    fixture f;
    litryn_publishing_report graph;
    litryn_document_report document;
    litryn_native_presentation p;
    litryn_native_report report;
    litryn_result result;
    CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
    CHECK(result == LITRYN_OK && !p.layout.overset);
    litryn_text_display_view d;
    CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
          d.line_count == 6);
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH, half = inch / 2;
    /* More takes the document's first indent and Second its level's style's; Head none, its
     * built-in look's; Flush its own none; Plain, the first of its text, and Body, directly after
     * a heading, none (LANGUAGE §4). */
    static const bool indented[6] = {false, false, false, true, false, true};
    for (size_t i = 0; i < 6; ++i)
    {
        if (litryn_text_display_line_placed(&d, i)->inline_origin !=
            inch + (indented[i] ? half : 0))
            fprintf(stderr, "inheritance line %zu: origin %lld\n", i,
                    (long long)litryn_text_display_line_placed(&d, i)->inline_origin);
        CHECK(litryn_text_display_line_placed(&d, i)->inline_origin ==
              inch + (indented[i] ? half : 0));
    }
    /* The heading inside the block stands 40pt high, the block's leading; the level-2 heading
     * outside it takes its own 20pt (a strut under the heading's own font height takes that). */
    const litryn_layout_unit forty = inch * 40 / 72;
    CHECK(litryn_text_display_line_placed(&d, 2)->block_start -
              litryn_text_display_line_placed(&d, 1)->block_start ==
          forty);
    CHECK(litryn_text_display_line_placed(&d, 5)->block_end -
              litryn_text_display_line_placed(&d, 5)->block_start <
          forty);
    litryn_native_presentation_destroy(&p);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    printf("PASS paragraph inheritance: the document style's first indent where a paragraph "
           "takes one, a block's leading in a heading inside it, own styles first\n");
    return true;
}

/* After a heading (LANGUAGE §4 "Indents"), only a positive first indent the paragraph inherits
 * goes: a hanging indent stays, as does a first indent its own block writes; a heading takes none,
 * its built-in look's. */
static bool native_indent_next_heading(litryn_font_opentype *fonts)
{
    static const char text[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start,"
        "first-indent:0.5in,space-before:0pt,space-after:0pt,composer:line)\n"
        "\\document(style: basic)\n"
        "\\style(hang,start-indent:0.5in,first-indent:-0.25in)\n"
        "\\style(own,first-indent:0.25in)\n"
        "\\page(p,width:8in,height:8in,bleed:0in){\n"
        "  \\frame(f,x:1in,y:1in,width:6in,height:6in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[f]){\\heading{One}\n\n\\block(hang){Hang}\n\n\\heading{Two}\n\n"
        "\\block(own){Own}}\n";
    fixture f;
    litryn_publishing_report graph;
    litryn_document_report document;
    litryn_native_presentation p;
    litryn_native_report report;
    litryn_result result;
    CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
    CHECK(result == LITRYN_OK && !p.layout.overset);
    litryn_text_display_view d;
    CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
          d.line_count == 4);
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    /* One and Two none, a heading's look; Hang its hang; Own its own. */
    const litryn_layout_unit origins[4] = {inch, inch + inch / 4, inch, inch + inch / 4};
    for (size_t i = 0; i < 4; ++i)
    {
        if (litryn_text_display_line_placed(&d, i)->inline_origin != origins[i])
            fprintf(stderr, "indent after line %zu: origin %lld\n", i,
                    (long long)litryn_text_display_line_placed(&d, i)->inline_origin);
        CHECK(litryn_text_display_line_placed(&d, i)->inline_origin == origins[i]);
    }
    litryn_native_presentation_destroy(&p);
    litryn_document_destroy(document.result);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    printf("PASS indent-next: a hang and an own block's first indent stay after a heading\n");
    return true;
}

static bool native_paragraph_keeps(litryn_font_opentype *fonts)
{
    for (unsigned composer = 0; composer < 2; ++composer)
        for (unsigned kind = 0; kind < 3; ++kind)
            for (unsigned scoped = 0; scoped < 2; ++scoped)
            {
                char source[2048];
                const int length = snprintf(
                    source, sizeof(source),
                    "\\style(basic, "
                    "font-family:\"Tinos\",font-size:12pt,align:start)\n"
                    "\\document(style: basic)\n"
                    "\\style(base,leading:16pt,space-before:0pt,space-after:0pt,%s)\n"
                    "\\style(child,base:base)\n"
                    "\\page(p,width:8in,height:10in,bleed:0in){\n"
                    "  "
                    "\\frame(early,x:1in,y:1in,width:1in,height:0.5in,inset:0in,gutter:0in,"
                    "columns:1)\n"
                    "  "
                    "\\frame(later,x:2in,y:2in,width:4in,height:2in,inset:0in,gutter:0in,"
                    "columns:1)\n"
                    "}\n"
                    "\\story(s,through:[early,later]){\\block(%scomposer:%s){%s%s\\newline()"
                    "B%sC%s}}\n"
                    "\n"
                    "\n",
                    kind == 0   ? "orphans:8"
                    : kind == 1 ? "widows:8"
                                : "keep-with-next:1",
                    scoped ? "" : "child,", composer ? "line" : "paragraph",
                    scoped ? "\\block(child){" : "",
                    kind == 2 ? "A" : "One two three four five six seven eight.",
                    kind == 2 ? "\n\n" : "\\newline()", scoped ? "}" : "");
                CHECK(length > 0 && (size_t)length < sizeof(source));
                fixture f;
                CHECK(create(&f, source, 0));
                litryn_publishing_report graph;
                CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                        source_id, f.authored, NULL, NULL,
                                                        &graph) == LITRYN_OK &&
                      graph.result);
                litryn_document_request request = document_request(&f);
                request.document.publishing = graph.result;
                litryn_document_report document;
                CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &document) ==
                          LITRYN_OK &&
                      document.result);
                litryn_paragraph_reuse *reuse;
                CHECK(litryn_text_layout_reuse_create(litryn_allocator_system(), &reuse) ==
                      LITRYN_OK);
                litryn_vector cold = {0};
                for (unsigned pass = 0; pass < 3; ++pass)
                {
                    const litryn_live_native_policy policy = {.fonts = fonts,
                                                              .hyphenation = TEST_HYPHENATION,
                                                              .publishing = graph.result,
                                                              .direct_story = true,
                                                              .reuse = pass ? reuse : NULL};
                    litryn_native_presentation p = {0};
                    litryn_native_report report;
                    /* orphans: 8 asks more lines than the early frame's two: it stands aside
                     * there, which keeps them, and the later frame takes the other three. */
                    const size_t early = kind == 0 ? 2 : 0, count = early + 3;
                    CHECK(story_capture(
                              litryn_allocator_system(), document.result, f.source, f.syntax,
                              f.authored, 91, &policy,
                              (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000},
                              &p, &report) == LITRYN_OK &&
                          !p.layout.overset && p.layout.placed_lines == count);
                    litryn_text_display_view d;
                    CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) ==
                              LITRYN_OK &&
                          d.line_count == count);
                    /* At each frame's top, its own 16pt's extra leading dropped (LANGUAGE
                     * "Frame alignment"): ten thirteenths of 1.6pt higher. */
                    const litryn_layout_unit rise = 73418245;
                    for (size_t i = 0; i < count; ++i)
                    {
                        const litryn_layout_unit at = i < early ? 1 : 2;
                        const size_t row = i < early ? i : i - early;
                        CHECK(litryn_text_display_line_page(&d, i) == 0 &&
                              litryn_text_display_line_placed(&d, i)->inline_origin ==
                                  at * LITRYN_LAYOUT_ONE_INCH &&
                              litryn_text_display_line_placed(&d, i)->block_start ==
                                  at * LITRYN_LAYOUT_ONE_INCH - rise +
                                      (litryn_layout_unit)row * 954437177 &&
                              p.layout.line_usage[i].body ==
                                  (i < early ? 1 : 4) * LITRYN_LAYOUT_ONE_INCH);
                    }
                    litryn_native_edit_view edits;
                    CHECK(litryn_native_edit_get(p.interaction.geometry, &edits) == LITRYN_OK &&
                          edits.count > 0);
                    litryn_native_edit_stop stop;
                    CHECK(litryn_native_edit_stop_get(p.interaction.geometry, edits.identity, 0,
                                                      &stop) == LITRYN_OK &&
                          stop.logical == 0 && !stop.after);
                    litryn_vector svg;
                    litryn_text_svg_work work;
                    CHECK(litryn_text_svg_fragment_observe(
                              litryn_allocator_system(), litryn_render_frame_display(p.frame),
                              svg_limits(), &svg, &work, NULL, NULL) == LITRYN_OK &&
                          svg_metadata(&svg, &d));
                    if (!pass)
                        cold = svg;
                    else
                    {
                        CHECK(svg.length == cold.length &&
                              !memcmp(svg.data, cold.data, svg.length));
                        litryn_vector_destroy(&svg);
                    }
                    litryn_native_presentation_destroy(&p);
                }
                litryn_vector_destroy(&cold);
                litryn_text_layout_reuse_destroy(reuse);
                litryn_document_destroy(document.result);
                litryn_document_report_release(&document);
                litryn_publishing_report_destroy(&graph);
                destroy(&f);
            }
    return true;
}

/* A run of a paragraph shorter than its two lines stands where moving its group from its frame's
 * top would set no better (LANGUAGE §6): a line alone in the second frame, the third holding a
 * taller one; the first line of a paragraph under the seven kept with it. A widow takes the line
 * before it out of a row beside an object. A footnote's area stands under the lowest line of the
 * row beside an object above it, not the row's last. */
static bool native_short_runs(litryn_font_opentype *fonts)
{
#define RUNS_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\page(p,width:4in,height:5in,bleed:0in){\n"
    static const standing_lines cases[] = {
        {RUNS_HEAD "\\frame(a,x:0.5in,y:0.25in,width:3in,height:0.6in,inset:0in)\n"
                   "\\frame(b,x:0.5in,y:1.25in,width:3in,height:0.6in,inset:0in)\n"
                   "\\frame(c,x:0.5in,y:2.25in,width:3in,height:0.6in,inset:0in)\n"
                   "\\frame(d,x:0.5in,y:3.25in,width:3in,height:0.6in,inset:0in)}\n"
                   "\\story(s,through:[a,b,c,d]){a\\newline()b\\newline()c\\newline()"
                   "\\format(font-size:30pt){Q}\\newline()d\\newline()e}\n",
         6,
         {1, 2, 5, 9, 13, 14}},
        {RUNS_HEAD "\\frame(a,x:0.5in,y:0.25in,width:3in,height:1.1in,inset:0in)\n"
                   "\\frame(b,x:0.5in,y:1.5in,width:3in,height:1.1in,inset:0in)\n"
                   "\\frame(c,x:0.5in,y:2.75in,width:3in,height:1.1in,inset:0in)}\n"
                   "\\story(s,through:[a,b,c]){\\block(keep-with-next:1){a\\newline()b\\newline()c"
                   "\\newline()d\\newline()e\\newline()f\\newline()g}\n\n"
                   "h\\newline()i\\newline()j}\n",
         10,
         {1, 2, 3, 4, 6, 7, 8, 9, 11, 12}},
        {RUNS_HEAD "\\frame(a,x:0.5in,y:0.25in,width:3in,height:0.85in,inset:0in)\n"
                   "\\frame(b,x:0.5in,y:1.5in,width:3in,height:0.85in,inset:0in)\n"
                   "\\rectangle(x:1.75in,y:0.75in,width:0.5in,height:0.35in,wrap:bounds)}\n"
                   "\\story(s,through:[a,b]){a\\newline()b\\newline()c\\newline()d\\newline()e}\n",
         5,
         {1, 2, 3, 6, 7}},
        {RUNS_HEAD "\\frame(a,x:0.5in,y:0.25in,width:3in,height:1.75in,inset:0in)\n"
                   "\\frame(b,x:0.5in,y:2.25in,width:3in,height:2in,inset:0in)\n"
                   "\\rectangle(x:1.75in,y:0.25in,width:0.5in,height:0.5in,wrap:bounds)}\n"
                   "\\story(s,through:[a,b]){\\format(font-size:60pt){Q}\\newline()x\\footnote{"
                   "1\\newline()2\\newline()3\\newline()4\\newline()5\\newline()6}}\n",
         9,
         {1, -1, 6, 6, 7, 13, 14, 15, 16}},
    };

#undef RUNS_HEAD
    CHECK(lines_stand(fonts, "short runs", cases, sizeof(cases) / sizeof(cases[0])));
    puts("PASS short runs stand where their group could stand no better, a widow takes a line from "
         "a row beside an object, and a footnote stands under that row's lowest line");
    return true;
}

static bool native_decorations(litryn_font_opentype *fonts)
{
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt, align:justify)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:6in,height:8in,bleed:0in,decorations:[base]){\n"
        "  \\frame(text,x:1in,y:2in,width:3in,height:2in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\page(q,width:6in,height:8in,bleed:0in,decorations:[base])\n"
        "\\story(body,through:[text]){\\block(composer:line){Editable}}\n"
        "\n"
        "\\artwork(base){\\frame(head,x:1in,y:0.5in,width:3in,height:1in){Parent "
        "\\echo{forwarded}}\\frame(blank,x:1in,y:6in,width:3in,height:1in){\\blankline()}"
        "\\frame(gap,x:1in,y:5in,width:3in,height:1in){\\echo{}}\\frame(folio,x:1in,"
        "y:7in,width:2in,height:0.5in){Page \\folio}}\n"
        "\\command(echo, takes: inline){ return doc.forward(body) }\n"
        "\\command(folio){ return doc.page_number() }\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    const litryn_result collected = litryn_publishing_build_libraries(
        litryn_allocator_system(), f.source, source_id, f.authored, NULL, NULL, &graph);
    if (collected != LITRYN_OK || !graph.result)
    {
        fprintf(stderr, "decorations graph status %d outcome %d origin %zu+%zu: %.*s\n", collected,
                graph.outcome, graph.origin.start, graph.origin.length, (int)graph.origin.length,
                source + graph.origin.start);
    }
    CHECK(collected == LITRYN_OK && graph.result);
    litryn_publishing_view model;
    CHECK(litryn_publishing_get(graph.result, &model) == LITRYN_OK && model.instance_count == 8 &&
          model.story_count == 9 && model.frame_count == 9);
    litryn_native_publication_request q = {.document = document_request(&f),
                                           .syntax = f.syntax,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .publication = 91,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    const litryn_result status =
        litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report);
    if (status != LITRYN_OK)
    {
        fprintf(stderr, "decorations publication status %d completed %zu document %d native %d\n",
                status, report.completed, report.document.outcome, report.native.phase);
    }
    CHECK(status == LITRYN_OK && report.completed == 9);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    for (size_t i = 0; i < model.story_count; ++i)
    {
        const litryn_native_presentation *child;
        CHECK(litryn_native_scene_child(scene, i, &child) == LITRYN_OK);
        litryn_native_edit_view edits;
        CHECK(litryn_native_edit_get(child->interaction.geometry, &edits) == LITRYN_OK);
        if (!i)
        {
            CHECK(edits.targets > 0 && litryn_forward_authority_count(&child->edits) == 1);
            continue;
        }
        CHECK(!edits.targets && !litryn_forward_target_count(&child->edits) &&
              !litryn_forward_authority_count(&child->edits));
        for (size_t k = 0; k < child->edits.mapping_count; ++k)
        {
            CHECK(litryn_forward_mapping_target(&child->edits, NULL, k) == SIZE_MAX);
        }
        for (size_t k = 0; k < edits.count * 2; ++k)
        {
            litryn_native_edit_stop stop;
            CHECK(litryn_native_edit_stop_get(child->interaction.geometry, edits.identity, k,
                                              &stop) != LITRYN_OK);
        }
        litryn_text_display_view display;
        CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &display) ==
              LITRYN_OK);
        if (i == 1 || i == 5 || i == 4 || i == 8)
        {
            /* Each copy is a text of one page, its own first, standing on its page. */
            CHECK(display.line_count == 1 && display.draw_count > 0 && display.page_count == 1 &&
                  litryn_native_line_page(&display, litryn_native_scene_stand(scene, i), 0) ==
                      (i <= 4 ? 0 : 1));
        }
        /* Even an explicit request cannot turn an instance into DIRECT_STORY. */
        litryn_forward_targets refused = {0};
        CHECK(litryn_visual_targets_create(
                  litryn_allocator_system(), litryn_render_frame_semantics(child->frame), f.source,
                  f.syntax, f.authored, q.capture.targets,
                  (litryn_visual_admission){
                      .kind = LITRYN_VISUAL_ADMIT_STORY, .publishing = graph.result, .story = i},
                  &refused) == LITRYN_ERROR_INVALID_ARGUMENT &&
              !refused.rows.sequence && !litryn_forward_authority_count(&refused));
    }
    litryn_vector svg;
    litryn_text_svg_work work;
    CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) == LITRYN_OK &&
          scene_occurrences(&svg, "<section data-page=") == 2);

    /* Each text is composed once for the pages that show the same, the folio alone once a page,
     * read-only as before; and again in each publication, for a total bounds its calls. */
    CHECK(litryn_story_store_create(litryn_allocator_system(), SIZE_MAX / 4, &q.stories) ==
          LITRYN_OK);
    for (unsigned warm = 0; warm < 2; ++warm)
    {
        litryn_native_publication *reused = NULL;
        litryn_native_publication_report observed;
        q.publication = 92 + warm;
        CHECK(publication_kept(litryn_allocator_system(), &q, &reused, &observed) == LITRYN_OK &&
              observed.stories_captured == 6 && !observed.stories_retained);
        litryn_vector actual;
        litryn_text_svg_work actual_work;
        const litryn_native_scene *fresh = litryn_native_publication_scene(reused);
        CHECK(scene_svg(fresh, litryn_allocator_system(), svg_limits(), &actual, &actual_work) ==
                  LITRYN_OK &&
              actual.length == svg.length && !memcmp(actual.data, svg.data, svg.length));
        const litryn_native_presentation *shown[9];
        for (size_t i = 0; i < 9; ++i)
        {
            CHECK(litryn_native_scene_child(fresh, i, &shown[i]) == LITRYN_OK &&
                  (!i || (!litryn_forward_target_count(&shown[i]->edits) &&
                          !litryn_forward_authority_count(&shown[i]->edits))));
        }
        CHECK(shown[1] == shown[5] && shown[2] == shown[6] && shown[3] == shown[7] &&
              shown[4] != shown[8]);
        litryn_vector_destroy(&actual);
        litryn_native_publication_destroy(reused);
    }
    litryn_story_store_destroy(q.stories);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    return true;
}

/* The lines of a story laid out through a native publication: each line's inline origin and end. */
static bool box_lines(litryn_font_opentype *fonts, const char *source, litryn_layout_unit *starts,
                      litryn_layout_unit *ends, size_t capacity, size_t *count)
{
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    const litryn_native_presentation *child = NULL;
    CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication), 0, &child) ==
              LITRYN_OK &&
          child);
    litryn_text_display_view v;
    CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) == LITRYN_OK &&
          v.line_count <= capacity);
    for (size_t i = 0; i < v.line_count; ++i)
    {
        starts[i] = litryn_text_display_line_placed(&v, i)->inline_origin;
        ends[i] = litryn_text_display_line_placed(&v, i)->inline_origin +
                  litryn_text_display_line_placed(&v, i)->logical_inline_advance;
    }
    *count = v.line_count;
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    return true;
}

/* A box's insets (LANGUAGE §6) move every line inside its block, a heading's and a list item's
 * with its hanging marker included, by the left inset; a right-to-left paragraph's lines end its
 * right inset short of the column, wherever their start. */
static bool native_box_insets(litryn_font_opentype *fonts)
{
#define BOX_PAGE \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\page(p,width:5in,height:4in,bleed:0in){\\frame(a,x:1in,y:0.5in,width:3in,height:3in)}\n"
    static const char *const sources[] = {
        BOX_PAGE
        "\\story(s,through:[a]){\\block(fill:black,inset:0pt){Intro.\n\n\\heading{Title}\n\n"
        "\\list{\\item{Item.}}}}\n",
        BOX_PAGE "\\story(s,through:[a]){\\block(fill:black,inset:(top:0pt,right:0.25in,bottom:0pt,"
                 "left:0.5in)){"
                 "Intro.\n\n\\heading{Title}\n\n\\list{\\item{Item.}}}}\n",
        BOX_PAGE "\\story(s,through:[a]){\\block(fill:black,inset:0pt){אבג דהו}}\n",
        BOX_PAGE "\\story(s,through:[a]){\\block(fill:black,inset:(top:0pt,right:0.25in,bottom:0pt,"
                 "left:0.5in)){"
                 "אבג דהו}}\n"};
#undef BOX_PAGE
    litryn_layout_unit starts[4][8], ends[4][8];
    size_t counts[4] = {0};
    for (size_t i = 0; i < 4; ++i)
    {
        CHECK(box_lines(fonts, sources[i], starts[i], ends[i], 8, &counts[i]));
    }
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    /* Intro, the heading, the marker and the item: each moved half an inch, none broken again. */
    CHECK(counts[0] == 4 && counts[1] == 4);
    for (size_t l = 0; l < 4; ++l)
    {
        CHECK(starts[1][l] == starts[0][l] + inch / 2 &&
              ends[1][l] - starts[1][l] == ends[0][l] - starts[0][l]);
    }
    /* Right to left: ending at the column's right edge, then its right inset short of it. */
    CHECK(counts[2] == 1 && counts[3] == 1 && ends[2][0] == 4 * inch &&
          ends[3][0] == 4 * inch - inch / 4 && starts[3][0] > inch + inch / 2);
    puts("PASS box insets move a block's lines, its heading and hanging marker; right to left too");
    return true;
}

#endif
