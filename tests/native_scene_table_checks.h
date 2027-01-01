/* Tables in the native scene: geometry, turned cells, moves, breaks, repeats and spans. */
#ifndef LITRYN_NATIVE_SCENE_TABLE_CHECKS_H
#define LITRYN_NATIVE_SCENE_TABLE_CHECKS_H

/* Tables (LANGUAGE §8), every place from the source's numbers: a 3in column holds columns of
 * 1in, 25% of the table (0.75in) and 1fr (the 1.25in left); lines are exactly 18pt (0.25in) with no
 * cell inset, so the first row is one line deep and the second its least height, 0.5in, where a
 * bottom-aligned cell's line sits at the row's foot. Each cell's line starts at its cell's left
 * edge, in the frame from 0.5in: A at 0.5in, B at 1.5in, C at 2.25in. Paint, behind the text: the
 * table's fill, the row rule under its first row, then its outer stroke. Text after the table
 * starts 6pt below its line. */
static bool native_table_geometry(litryn_font_opentype *fonts)
{
    static const char source[] =
        "\\let(ink:(r:30,g:60,b:90),sand:(r:222,g:203,b:164))\n"
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt,align:start)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:2.5in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a]){\\table(column-widths:[1in,25%,1fr],cell-inset:0in,fill:sand,"
        "stroke:ink,row-rule:(paint:ink,width:0.5pt)){\\row{A | B | C}\n"
        "\\row(min-height:0.5in){D | \\cell(vertical-align:bottom){E} | F}}\n\nAfter.}\n";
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
    CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) == LITRYN_OK);
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH;
    /* A B C, D E F, After: block start (quarters of an inch) and inline start (in quarters). */
    static const long long expected[7][2] = {{1, 2}, {1, 6}, {1, 9}, {2, 2},
                                             {3, 6}, {2, 9}, {4, 2}};
    if (v.line_count != 7)
        fprintf(stderr, "table lines %zu\n", v.line_count);
    CHECK(v.line_count == 7);
    for (size_t i = 0; i < 7; ++i)
    {
        const litryn_layout_unit top = expected[i][0] * in / 4 + (i == 6 ? in / 12 : 0);
        if (litryn_text_display_line_placed(&v, i)->block_start != top ||
            litryn_text_display_line_placed(&v, i)->inline_origin != expected[i][1] * in / 4)
            fprintf(stderr, "table line %zu: block %lld inline %lld\n", i,
                    (long long)litryn_text_display_line_placed(&v, i)->block_start,
                    (long long)litryn_text_display_line_placed(&v, i)->inline_origin);
        CHECK(litryn_text_display_line_placed(&v, i)->block_start == top &&
              litryn_text_display_line_placed(&v, i)->inline_origin == expected[i][1] * in / 4 &&
              litryn_text_display_line_placed(&v, i)->block_end -
                      litryn_text_display_line_placed(&v, i)->block_start ==
                  in / 4);
    }
    static const char *const records[] = {
        /* The table's fill: its columns' width, from its first row's top to its last's foot. */
        ("\" d=\"M 0.500000000 0.250000000 L 3.500000000 0.250000000 L 3.500000000 1.000000000 "
         "L 0.500000000 1.000000000 Z\" fill=\"#decba4\""),
        /* The row rule: its first row's bottom edge. */
        "0.500000000\" fill=\"none\" stroke=\"#1e3c5a\" stroke-width=\"0.006944444\"",
        /* The outer stroke last. */
        ("\" d=\"M 0.500000000 0.250000000 L 3.500000000 0.250000000 L 3.500000000 1.000000000 "
         "L 0.500000000 1.000000000 Z\" fill=\"none\" stroke=\"#1e3c5a\"")};
    size_t previous = 0;
    for (size_t i = 0; i < sizeof(records) / sizeof(records[0]); ++i)
    {
        const char *at = strstr((const char *)svg.data + previous, records[i]);
        if (!at)
            fprintf(stderr, "table record %zu: %s\n%.*s\n", i, records[i], (int)svg.length,
                    (const char *)svg.data);
        CHECK(at);
        previous = (size_t)(at - (const char *)svg.data) + 1;
    }
    CHECK(scene_occurrences(&svg, "data-graphic=") == 3);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    puts("PASS a table's columns, rows, aligned cell and paint follow its source's numbers");
    return true;
}

/* A table written wider than the 4in column less its indents is as wide as that, its columns
 * narrowed in proportion (LANGUAGE "Tables"), the problem at its first text: it is set and painted
 * as one written so. In frames of 4in and 3in a table is as wide as the narrower in both, which is
 * no problem. */
static bool native_table_narrowed(litryn_font_opentype *fonts)
{
    static const struct
    {
        const char *wide, *narrowed, *before, *after, *second;
    } cases[] = {
        /* Lengths; an `fr` column has an even share of the table, here 2in of 8in. */
        {"column-widths:[4in,12in]", "column-widths:[1in,3in]", "", "", ""},
        {"column-widths:[6in,1fr]", "column-widths:[3in,1in]", "", "", ""},
        /* A width over the column's is the column's, and a percentage is of that. */
        {"width:9in,column-widths:[25%,1fr]", "column-widths:[1in,3in]", "", "", ""},
        {"width:9in,column-widths:[6in,2in]", "column-widths:[3in,1in]", "", "", ""},
        /* In a list's item, whose indent is 1in, and in frames of two widths. */
        {"column-widths:[3in,3in]", "column-widths:[1.5in,1.5in]", "\\list{\\item{First \n\n", "}}",
         ""},
        {"column-widths:[2in,2in]", "column-widths:[1.5in,1.5in]", "", "", ",b"},
        {"column-widths:[1fr,1fr]", "column-widths:[1.5in,1.5in]", "", "", ",b"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        char text[2][1024];
        for (size_t k = 0; k < 2; ++k)
        {
            const int n = snprintf(
                text[k], sizeof(text[k]),
                "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,align:start)\n"
                "\\style(for:\\list,start-indent:1in)\n"
                "\\document(style:basic)\n"
                "\\page(p,width:6in,height:8in,bleed:0in){\n"
                "  \\frame(a,x:1in,y:1in,width:4in,height:%s,inset:0in)\n"
                "  \\frame(b,x:1in,y:3in,width:3in,height:3in,inset:0in)\n"
                "}\n"
                "\\story(s,through:[a%s]){%s\\table(stroke:none,%s){"
                "\\row{Alpha | beta gamma delta}\n\\row{Epsilon | zeta}\n\\row{Eta | theta}}%s}\n",
                *cases[i].second ? "0.6in" : "3in", cases[i].second, cases[i].before,
                k ? cases[i].narrowed : cases[i].wide, cases[i].after);
            CHECK(n > 0 && (size_t)n < sizeof(text[k]));
        }
        const bool whole = *cases[i].second && strstr(cases[i].wide, "fr");
        CHECK(stands_in_plain(
            fonts, text[0], text[1],
            whole ? LITRYN_PUBLISHING_HINT_NONE : LITRYN_PUBLISHING_HINT_TABLE_WIDTH, "Alpha"));
    }
    return true;
}

/* A table whose columns come to exactly what its column has room for fills it (LANGUAGE "Tables"),
 * whatever its lengths and the column's two edges are rounded to: each pair of edges here rounds
 * another way. Nothing is told of it, and no cell passes the column. One of a hundredth of a
 * millimetre more is told. */
static bool native_table_filled(litryn_font_opentype *fonts)
{
    static const char *const places[] = {"10mm", "15mm", "17.3mm", "0.7mm", "1in", "33.1pt"};

    static const struct
    {
        const char *columns, *more; /* And the row's cells past two. */
        bool wider;
    } cases[] = {
        {"column-widths:[90mm,90mm]", "", false},
        {"column-widths:[12mm,55mm,46mm,46mm,21mm]", " | c | d | e", false},
        {"column-widths:[33.3mm,66.7mm,69.99mm,10.01mm]", " | c | d", false},
        {"column-widths:[50%,90mm]", "", false},
        {"column-widths:[90mm,25%,25%]", " | c", false},
        {"width:180mm", "", false},
        {"width:180mm,column-widths:[1fr,90mm]", "", false},
        {"column-widths:[90mm,90.01mm]", "", true},
        {"width:180.01mm", "", true},
        {"column-widths:[90mm,90mm,1fr]", " | c", true}, /* Nothing is left for the last. */
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        for (size_t k = 0; k < sizeof(places) / sizeof(*places); ++k)
        {
            char text[1024];
            const int n = snprintf(
                text, sizeof(text),
                "\\style(basic,font-family:\"Tinos\",font-size:6pt,leading:8pt,align:start)\n"
                "\\document(style:basic)\n"
                "\\page(p,width:297mm,height:210mm,bleed:0mm){\n"
                "  \\frame(a,x:%s,y:1in,width:190mm,height:3in,inset:(left:4mm,right:6mm))\n}\n"
                "\\story(s,through:[a]){\\table(stroke:none,cell-inset:0mm,%s){"
                "\\row{a | b%s}}}\n",
                places[k], cases[i].columns, cases[i].more);
            CHECK(n > 0 && (size_t)n < sizeof(text));
            fixture f;
            litryn_publishing_report graph;
            litryn_document_report document;
            litryn_native_presentation p;
            litryn_native_report report;
            litryn_result result;
            CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
            if (result != LITRYN_OK || p.stand_ins.length != cases[i].wider)
                fprintf(stderr, "%s at %s: %d, %zu problems\n", cases[i].columns, places[k],
                        (int)result, p.stand_ins.length);
            CHECK(result == LITRYN_OK && p.stand_ins.length == cases[i].wider);
            litryn_text_display_view v;
            CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &v) == LITRYN_OK &&
                  v.line_count >= 2);
            const litryn_line_box first = litryn_text_display_line_box(&v, 0);
            for (size_t line = 1; line < v.line_count; ++line)
            {
                const litryn_line_box box = litryn_text_display_line_box(&v, line);
                CHECK(box.left == first.left && box.right == first.right &&
                      litryn_text_display_line_placed(&v, line)->inline_origin < box.right);
            }
            litryn_native_presentation_destroy(&p);
            litryn_document_destroy(document.result);
            litryn_publishing_report_destroy(&graph);
            destroy(&f);
        }
    }
    return true;
}

/* A turned cell (`rotation`, LANGUAGE §8), half a turn: re-derived from the same table set with
 * `rotation: 0deg`, every line stays where it was, and each glyph of the turned cell's lines stands
 * at (start + end - x, top + bottom - y), turned to (-1, 0), where start and end are the cell's
 * content edges from the source's numbers (its column, 1.5in to 3.5in on the page, no inset) and
 * top and bottom its lines' extent; every other glyph is untouched and upright. `rotation: 0deg`
 * paints byte for byte as no rotation, and the half-turned cell's lines are turned. */
static bool native_table_turned(litryn_font_opentype *fonts)
{
#define TURNED_SOURCE(turn) \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\page(p,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:2.5in,inset:0in)\n" \
    "}\n" \
    "\\story(s,through:[a]){\\table(stroke:none,column-widths:[1in,1fr],cell-inset:0in){" \
    "\\row{Name | \\cell(" turn "){Turned over and over in its cell until it breaks}}\n" \
    "\\row{Under | Upright}}\n\nAfter.}\n"
    static const char *const sources[3] = {TURNED_SOURCE("fill:none"),
                                           TURNED_SOURCE("rotation:0deg,fill:none"),
                                           TURNED_SOURCE("rotation:180deg,fill:none")};
#undef TURNED_SOURCE
    fixture f[3];
    litryn_vector svg[3];
    litryn_native_publication *publication[3] = {0};
    litryn_publishing *graph[3] = {0};
    litryn_text_display_view v[3];
    const litryn_native_presentation *child = NULL;
    for (size_t k = 0; k < 3; ++k)
    {
        CHECK(edges_page_svg(fonts, sources[k], &svg[k], &publication[k], &graph[k], &f[k]));
        CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication[k]), 0,
                                        &child) == LITRYN_OK &&
              child);
        CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v[k]) ==
              LITRYN_OK);
    }
    CHECK(svg[0].length == svg[1].length && !memcmp(svg[0].data, svg[1].data, svg[0].length));
    const litryn_text_display_view *flat = &v[1], *turned = &v[2];
    CHECK(flat->line_count == turned->line_count && flat->draw_count == turned->draw_count &&
          flat->line_count > 4);
    /* The turned cell's lines: those starting at its column's left, 1.5in, above the second row,
     * whose first cell's line is the second line starting at the first column's, 0.5in. */
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH;
    litryn_layout_unit top = INT64_MAX, bottom = INT64_MIN, second_row = 0;
    bool in_cell[64] = {0};
    CHECK(flat->line_count <= 64);
    for (size_t i = 0, firsts = 0; i < flat->line_count && firsts < 2; ++i)
    {
        firsts += litryn_text_display_line_placed(flat, i)->inline_origin == in / 2;
        second_row = litryn_text_display_line_placed(flat, i)->block_start;
    }
    for (size_t i = 0; i < flat->line_count; ++i)
    {
        const litryn_glyph_geometry_line a_value = litryn_text_display_line_at(flat, i);
        const litryn_glyph_geometry_line b_value = litryn_text_display_line_at(turned, i);
        const litryn_glyph_geometry_line *a = &a_value, *b = &b_value;
        CHECK(a->block_start == b->block_start && a->block_end == b->block_end &&
              a->baseline == b->baseline && a->inline_origin == b->inline_origin && !a->turned);
        in_cell[i] = a->inline_origin == 3 * in / 2 && a->block_start < second_row;
        CHECK(b->turned == in_cell[i]);
        if (in_cell[i])
        {
            top = a->block_start < top ? a->block_start : top;
            bottom = a->block_end > bottom ? a->block_end : bottom;
        }
    }
    CHECK(top == in / 4 && bottom > top + in / 4); /* Two lines or more, from the frame's top. */
    size_t moved = 0;
    for (size_t i = 0; i < flat->draw_count; ++i)
    {
        const litryn_text_draw a = litryn_text_display_draw_at(flat, i);
        const litryn_text_draw b = litryn_text_display_draw_at(turned, i);
        const litryn_text_draw_style as = litryn_text_display_style_at(flat, a.style);
        const litryn_text_draw_style bs = litryn_text_display_style_at(turned, b.style);
        CHECK(a.geometry.line == b.geometry.line && a.geometry.line < flat->line_count &&
              !as.axes[0] && !as.axes[1]);
        if (!in_cell[a.geometry.line])
        {
            CHECK(b.geometry.inline_origin == a.geometry.inline_origin &&
                  b.geometry.block_origin == a.geometry.block_origin && !bs.axes[0] && !bs.axes[1]);
            continue;
        }
        ++moved;
        CHECK(b.geometry.inline_origin == 3 * in / 2 + 7 * in / 2 - a.geometry.inline_origin &&
              b.geometry.block_origin == top + bottom - a.geometry.block_origin &&
              bs.axes[0] == -(INT64_C(1) << 32) && !bs.axes[1]);
    }
    CHECK(moved > 20);
    /* Its caret stands turned with its glyphs (turned cells): its regions
     * are outlines carrying the edit target an upright cell's would, which a point inside it finds,
     * and a turned cell's caret ends are its unturned ends turned half over (top below bottom). */
    litryn_inspection_view iv;
    litryn_inspection_work iw;
    CHECK(child->inspection &&
          litryn_native_inspection_get(child->inspection, &iv, &iw) == LITRYN_OK);
    size_t targets = 0, turned_regions = 0;
    for (size_t i = 0; i < iv.region_count; ++i)
    {
        litryn_inspection_region region;
        CHECK(litryn_native_inspection_region(child->inspection, i, &region) == LITRYN_OK);
        CHECK(region.line < turned->line_count);
        if (in_cell[region.line] && region.cluster != SIZE_MAX)
        {
            ++turned_regions;
            CHECK(region.kind == LITRYN_INSPECTION_OUTLINE &&
                  region.edit_state == LITRYN_INSPECTION_EDIT_TARGET);
        }
        targets += region.edit_state == LITRYN_INSPECTION_EDIT_TARGET;
    }
    CHECK(turned_regions && targets);
    size_t ids[8];
    size_t scratch[64];
    litryn_inspection_hit hit;
    const litryn_i64 px = 5 * in / 2, py = (top + bottom) / 2;
    CHECK(litryn_native_inspection_hit(child->inspection, iv.identity, 0, px, py,
                                       (litryn_inspection_scratch){scratch, 64}, ids, 8,
                                       &hit) == LITRYN_OK &&
          hit.edit_state == LITRYN_INSPECTION_EDIT_TARGET);
    const litryn_native_edit *geometry = child->interaction.geometry;
    litryn_native_edit_view ev;
    CHECK(litryn_native_edit_get(geometry, &ev) == LITRYN_OK && ev.bent);
    size_t bent = SIZE_MAX;
    for (size_t i = 0; i < ev.count && bent == SIZE_MAX; ++i)
    {
        litryn_native_edit_cell cell;
        CHECK(litryn_native_edit_read_cell(geometry, i, &cell) == LITRYN_OK);
        bent = cell.bent ? i : SIZE_MAX;
    }
    CHECK(bent != SIZE_MAX);
    litryn_native_edit_stop stop;
    litryn_i64 ends[4];
    litryn_native_edit_bend bend;
    CHECK(litryn_native_edit_stop_get(geometry, ev.identity, 2 * bent, &stop) == LITRYN_OK &&
          litryn_native_edit_stop_ends(geometry, ev.identity, 2 * bent, ends) == LITRYN_OK &&
          litryn_native_edit_bend_get(geometry, bent, &bend) == LITRYN_OK);
    CHECK(bend.axes[0] == -(INT64_C(1) << 32) && !bend.axes[1] && !bend.axes[2] &&
          bend.axes[3] == -(INT64_C(1) << 32) && ends[0] == ends[2] && ends[1] > ends[3] &&
          ends[0] == bend.place[0] - (stop.x - bend.anchor[0]) &&
          ends[1] == bend.place[1] - (stop.top - bend.anchor[1]));
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&svg[k]);
        litryn_native_publication_destroy(publication[k]);
        litryn_publishing_destroy(graph[k]);
        destroy(&f[k]);
    }
    puts("PASS a half-turned cell's glyphs and caret stand turned about its lines' block, all else "
         "in place");
    return true;
}

/* Turned cells with no ink on a line (an empty written cell turned half over, a quarter-turned
 * cell ending in a hard line break) and a turned cell of two paragraphs: the upright text in their
 * column above and below them keeps its edit target where a point lands on it. */
static bool native_table_turned_blank(litryn_font_opentype *fonts)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt,align:start)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:4in,height:4in,bleed:0in){\n"
        "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:3.5in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a]){\\table(stroke:none,column-widths:[1in,1fr],cell-inset:0in){"
        "\\row{A | Upright above}\n"
        "\\row{B | \\cell(rotation:180deg){}}\n"
        "\\row(min-height:1in){C | \\cell(rotation:90deg){x\\newline()}}\n"
        "\\row{D | \\cell(rotation:180deg){One.\n\nTwo.}}\n"
        "\\row(min-height:1in){E | \\cell(rotation:270deg){Three.\n\nFour.}}\n"
        "\\row{F | Upright below}}\n\nAfter.}\n";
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
    CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) == LITRYN_OK);
    litryn_inspection_view iv;
    litryn_inspection_work iw;
    CHECK(child->inspection &&
          litryn_native_inspection_get(child->inspection, &iv, &iw) == LITRYN_OK);
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH;
    size_t checked = 0, turned = 0;
    for (size_t i = 0; i < v.line_count; ++i)
    {
        turned += litryn_text_display_line_placed(&v, i)->turned;
        /* The upright lines in the second column: a point on each finds its edit target. */
        if (litryn_text_display_line_placed(&v, i)->turned ||
            litryn_text_display_line_placed(&v, i)->inline_origin != 3 * in / 2 ||
            !litryn_text_display_line_at(&v, i).glyph_count)
            continue;
        size_t ids[8];
        size_t scratch[64];
        litryn_inspection_hit hit;
        CHECK(litryn_native_inspection_hit(
                  child->inspection, iv.identity, 0,
                  litryn_text_display_line_placed(&v, i)->inline_origin + in / 20,
                  (litryn_text_display_line_placed(&v, i)->block_start +
                   litryn_text_display_line_placed(&v, i)->block_end) /
                      2,
                  (litryn_inspection_scratch){scratch, 64}, ids, 8, &hit) == LITRYN_OK);
        if (hit.edit_state != LITRYN_INSPECTION_EDIT_TARGET)
            fprintf(stderr, "turned blank: line %zu hit state %d\n", i, (int)hit.edit_state);
        CHECK(hit.edit_state == LITRYN_INSPECTION_EDIT_TARGET);
        ++checked;
    }
    CHECK(checked == 2 && turned >= 6);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    puts("PASS turned cells with blank lines and of two paragraphs leave upright text its target");
    return true;
}

/* Every `<path data-rule="1 line face left top right bottom"` of a page's SVG, in order. */
static size_t rule_boxes(const litryn_vector *svg, long long boxes[][4], size_t room)
{
    static const char marker[] = "<path data-rule=\"1 ";
    const char *bytes = svg->data;
    size_t n = 0;
    for (size_t i = 0; i + sizeof(marker) - 1 <= svg->length; ++i)
    {
        long long line, face;
        if (memcmp(bytes + i, marker, sizeof(marker) - 1) || n == room ||
            sscanf(bytes + i + sizeof(marker) - 1, "%lld %lld %lld %lld %lld %lld", &line, &face,
                   &boxes[n][0], &boxes[n][1], &boxes[n][2], &boxes[n][3]) != 6)
            continue;
        ++n;
    }
    return n;
}

/* Strike, underline and overline in a turned cell (`rotation`, LANGUAGE §8) are drawn turned
 * with its text, re-derived from the same text set upright in a cell 2in wide: each rule keeps its
 * unturned extent and baseline, and its box in the page's SVG is the upright one's turned as the
 * cell's glyphs are: half a turn about the lines' block, (3.5in + 1.5in - x, top + bottom - y); a
 * quarter, (1.5in + y - t, t + M - (x - 1.5in)), and three quarters, (3in - (y - t), t + x -
 * 1.5in), M the widest line's advance and t the row's top. */
static bool native_table_turned_rules(litryn_font_opentype *fonts)
{
#define RULED_SOURCE(widths, cell) \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\page(p,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:2.5in,inset:0in)\n" \
    "}\n" \
    "\\story(s,through:[a]){\\table(stroke:none,column-widths:" widths \
    ",cell-inset:0in,align:start){" \
    "\\row{Name | \\cell(" cell "){Struck \\strike{out}\\newline()\\underline{under} and " \
    "\\format(overline:true){over}}}}\n\nAfter.}\n"
    static const char *const sources[4] = {RULED_SOURCE("[1in,2in]", "fill:none"),
                                           RULED_SOURCE("[1in,2in]", "rotation:180deg"),
                                           RULED_SOURCE("[1in,1.5in]", "rotation:90deg"),
                                           RULED_SOURCE("[1in,1.5in]", "rotation:270deg")};
#undef RULED_SOURCE
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH;
    fixture f[4];
    litryn_vector svg[4];
    litryn_native_publication *publication[4] = {0};
    litryn_publishing *graph[4] = {0};
    litryn_text_display_view v[4];
    long long boxes[4][8][4];
    size_t counts[4];
    for (size_t k = 0; k < 4; ++k)
    {
        CHECK(edges_page_svg(fonts, sources[k], &svg[k], &publication[k], &graph[k], &f[k]));
        const litryn_native_presentation *child = NULL;
        CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication[k]), 0,
                                        &child) == LITRYN_OK &&
              child);
        CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v[k]) ==
              LITRYN_OK);
        counts[k] = rule_boxes(&svg[k], boxes[k], 8);
    }
    const litryn_text_display_view *flat = &v[0];
    litryn_layout_unit widest = 0;
    for (size_t i = 0; i < flat->line_count; ++i)
    {
        if (litryn_text_display_line_placed(flat, i)->inline_origin == 3 * in / 2 &&
            litryn_text_display_line_placed(flat, i)->block_start < in)
        {
            widest = litryn_text_display_line_placed(flat, i)->logical_inline_advance > widest
                         ? litryn_text_display_line_placed(flat, i)->logical_inline_advance
                         : widest;
        }
    }
    CHECK(flat->rule_count == 3 && counts[0] == 3 && widest > in / 2 && widest < 3 * in / 2);
    for (size_t k = 1; k < 4; ++k)
    {
        const litryn_text_display_view *turned = &v[k];
        CHECK(turned->rule_count == 3 && counts[k] == 3);
        litryn_layout_unit top = INT64_MAX, bottom = INT64_MIN;
        for (size_t i = 0; i < turned->line_count; ++i)
        {
            if (litryn_text_display_line_placed(turned, i)->turned)
            {
                top = litryn_text_display_line_placed(turned, i)->block_start < top
                          ? litryn_text_display_line_placed(turned, i)->block_start
                          : top;
                bottom = litryn_text_display_line_placed(turned, i)->block_end > bottom
                             ? litryn_text_display_line_placed(turned, i)->block_end
                             : bottom;
            }
        }
        CHECK(top == in / 4);
        for (size_t r = 0; r < 3; ++r)
        {
            const litryn_text_rule ra = litryn_text_display_rule_at(flat, r),
                                   rb = litryn_text_display_rule_at(turned, r), *a = &ra, *b = &rb;
            CHECK(a->kind == b->kind && a->inline_start == b->inline_start &&
                  a->inline_end == b->inline_end && a->baseline == b->baseline && !a->axes[0] &&
                  !a->axes[1] && litryn_text_display_line_placed(turned, b->line)->turned &&
                  (b->axes[0] || b->axes[1]));
            const long long *u = boxes[0][r], *w = boxes[k][r];
            long long want[4];
            if (k == 1)
            {
                want[0] = 5 * in - u[2];
                want[1] = top + bottom - u[3];
                want[2] = 5 * in - u[0];
                want[3] = top + bottom - u[1];
            }
            else if (k == 2)
            {
                want[0] = 3 * in / 2 + u[1] - top;
                want[1] = top + widest - (u[2] - 3 * in / 2);
                want[2] = 3 * in / 2 + u[3] - top;
                want[3] = top + widest - (u[0] - 3 * in / 2);
            }
            else
            {
                want[0] = 3 * in - (u[3] - top);
                want[1] = top + u[0] - 3 * in / 2;
                want[2] = 3 * in - (u[1] - top);
                want[3] = top + u[2] - 3 * in / 2;
            }
            if (memcmp(want, w, sizeof(want)))
                fprintf(stderr,
                        "turned rule %zu/%zu: %lld %lld %lld %lld want %lld %lld %lld %lld\n", k, r,
                        w[0], w[1], w[2], w[3], want[0], want[1], want[2], want[3]);
            CHECK(!memcmp(want, w, sizeof(want)));
        }
    }
    for (size_t k = 0; k < 4; ++k)
    {
        litryn_vector_destroy(&svg[k]);
        litryn_native_publication_destroy(publication[k]);
        litryn_publishing_destroy(graph[k]);
        destroy(&f[k]);
    }
    puts("PASS a strike, an underline and an overline in a cell turned 90, 180 and 270 degrees "
         "stand "
         "turned with its glyphs, each the upright rule's box turned exactly");
    return true;
}

#include "turn_map.h"

/* An inline picture in a turned cell (`rotation`, LANGUAGE §8) turns with its text, re-derived
 * from the same text set upright in a cell 2in wide: its box, placed unturned on its line as an
 * upright cell places it (the same start and baseline), stands turned exactly as the cell's
 * glyphs: half a turn about the lines' block, a quarter at (1.5in + y - t, t + M - (x - 1.5in)),
 * three quarters at (3in - (y - t), t + x - 1.5in), M the widest line's advance (the picture's
 * width counted) and t the row's top; its scope's matrix in the page's SVG is that turn. */
static bool native_table_turned_pictures(litryn_font_opentype *fonts)
{
#define PICTURED_SOURCE(widths, cell) \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\artwork(sq){\\rectangle(x:0in,y:0in,width:0.25in,height:0.3in)}\n" \
    "\\page(p,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:2.5in,inset:0in)\n" \
    "}\n" \
    "\\story(s,through:[a]){\\table(stroke:none,column-widths:" widths \
    ",cell-inset:0in,align:start){" \
    "\\row{Name | \\cell(" cell "){Turned \\group(width:0.25in,height:0.3in){\\sq} on\\newline()" \
    "its side}}}\n\nAfter.}\n"
    static const char *const sources[4] = {PICTURED_SOURCE("[1in,2in]", "fill:none"),
                                           PICTURED_SOURCE("[1in,2in]", "rotation:180deg"),
                                           PICTURED_SOURCE("[1in,1.5in]", "rotation:90deg"),
                                           PICTURED_SOURCE("[1in,1.5in]", "rotation:270deg")};
#undef PICTURED_SOURCE
    static const char *const matrices[4] = {
        NULL, "transform=\"matrix(-1.000000000 0.000000000 0.000000000 -1.000000000 ",
        "transform=\"matrix(0.000000000 -1.000000000 1.000000000 0.000000000 ",
        "transform=\"matrix(0.000000000 1.000000000 -1.000000000 0.000000000 "};
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH;
    fixture f[4];
    litryn_vector svg[4];
    litryn_native_publication *publication[4] = {0};
    litryn_publishing *graph[4] = {0};
    litryn_text_display_view v[4];
    litryn_native_figure figure[4];
    for (size_t k = 0; k < 4; ++k)
    {
        CHECK(edges_page_svg(fonts, sources[k], &svg[k], &publication[k], &graph[k], &f[k]));
        const litryn_native_presentation *child = NULL;
        CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication[k]), 0,
                                        &child) == LITRYN_OK &&
              child);
        CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v[k]) ==
              LITRYN_OK);
        CHECK(child->figures.length == 1);
        figure[k] = ((const litryn_native_figure *)child->figures.data)[0];
        CHECK(figure[k].in_line && (k ? figure[k].axes[0] || figure[k].axes[1]
                                      : !figure[k].axes[0] && !figure[k].axes[1]));
        CHECK(!matrices[k] || scene_occurrences(&svg[k], matrices[k]) == 1);
    }
    const litryn_text_display_view *flat = &v[0];
    litryn_layout_unit widest = 0;
    for (size_t i = 0; i < flat->line_count; ++i)
    {
        if (litryn_text_display_line_placed(flat, i)->inline_origin == 3 * in / 2 &&
            litryn_text_display_line_placed(flat, i)->block_start < in)
        {
            widest = litryn_text_display_line_placed(flat, i)->logical_inline_advance > widest
                         ? litryn_text_display_line_placed(flat, i)->logical_inline_advance
                         : widest;
        }
    }
    /* The upright box: from its start on its line, its bottom on the baseline. */
    const litryn_layout_unit w = in / 4, h = 3 * in / 10;
    const litryn_layout_unit x0 = figure[0].inline_start,
                             y1 = litryn_text_display_line_placed(flat, figure[0].line)->baseline;
    const litryn_layout_unit x1 = x0 + w, y0 = y1 - h;
    CHECK(widest > in / 2 && widest < 3 * in / 2);
    for (size_t k = 1; k < 4; ++k)
    {
        const litryn_text_display_view *turned = &v[k];
        const litryn_native_figure *g = &figure[k];
        const litryn_layout_unit base = litryn_text_display_line_placed(turned, g->line)->baseline;
        CHECK(litryn_text_display_line_placed(turned, g->line)->turned && g->inline_start == x0 &&
              base == y1);
        litryn_layout_unit top = INT64_MAX, bottom = INT64_MIN;
        for (size_t i = 0; i < turned->line_count; ++i)
        {
            if (litryn_text_display_line_placed(turned, i)->turned)
            {
                top = litryn_text_display_line_placed(turned, i)->block_start < top
                          ? litryn_text_display_line_placed(turned, i)->block_start
                          : top;
                bottom = litryn_text_display_line_placed(turned, i)->block_end > bottom
                             ? litryn_text_display_line_placed(turned, i)->block_end
                             : bottom;
            }
        }
        const litryn_layout_unit t = in / 4;
        /* A quarter turn's row is its widest line deep: "After." starts there. */
        CHECK(top == t &&
              (k == 1 ||
               litryn_text_display_line_placed(turned, turned->line_count - 1)->block_start ==
                   t + widest));
        int64_t a[2], b[2];
        CHECK(litryn_turn_point(g->axes, g->place, g->anchor, x0, y0, a) == LITRYN_OK &&
              litryn_turn_point(g->axes, g->place, g->anchor, x1, y1, b) == LITRYN_OK);
        const int64_t box[4] = {a[0] < b[0] ? a[0] : b[0], a[1] < b[1] ? a[1] : b[1],
                                a[0] < b[0] ? b[0] : a[0], a[1] < b[1] ? b[1] : a[1]};
        int64_t want[4];
        if (k == 1)
        {
            want[0] = 5 * in - x1;
            want[1] = top + bottom - y1;
            want[2] = 5 * in - x0;
            want[3] = top + bottom - y0;
        }
        else if (k == 2)
        {
            want[0] = 3 * in / 2 + y0 - t;
            want[1] = t + widest - (x1 - 3 * in / 2);
            want[2] = 3 * in / 2 + y1 - t;
            want[3] = t + widest - (x0 - 3 * in / 2);
        }
        else
        {
            want[0] = 3 * in - (y1 - t);
            want[1] = t + x0 - 3 * in / 2;
            want[2] = 3 * in - (y0 - t);
            want[3] = t + x1 - 3 * in / 2;
        }
        if (memcmp(box, want, sizeof(want)))
            fprintf(stderr, "turned picture %zu: %lld %lld %lld %lld want %lld %lld %lld %lld\n", k,
                    (long long)box[0], (long long)box[1], (long long)box[2], (long long)box[3],
                    (long long)want[0], (long long)want[1], (long long)want[2], (long long)want[3]);
        CHECK(!memcmp(box, want, sizeof(want)));
    }
    for (size_t k = 0; k < 4; ++k)
    {
        litryn_vector_destroy(&svg[k]);
        litryn_native_publication_destroy(publication[k]);
        litryn_publishing_destroy(graph[k]);
        destroy(&f[k]);
    }
    puts("PASS an inline picture in a cell turned 90, 180 and 270 degrees stands turned with its "
         "glyphs, its box the upright one's turned exactly, its row the widest line deep");
    return true;
}

/* Quarter turns (`rotation: 90deg | 270deg`, LANGUAGE §8), re-derived from the same text set
 * upright in a cell wide enough to hold each of its lines unbroken (2in, no inset): the turned
 * cell's measure M is the widest of those lines (their advance), on every turned line; each glyph
 * at (u, v) from the upright cell's first line's start and top stands, a quarter turned, at
 * (1.5in + v, t + M - u) turned to (0, -1), three quarters at (3in - v, t + u) turned to (0, 1),
 * where 1.5in and 3in are the turned cell's content edges and t its first line's top, the row's
 * top; the row is M deep, with no `min-height`, so the text after the table starts M below the
 * frame's top. In a row whose `min-height` (2in) is deeper, a cell turned a quarter and aligned to
 * the bottom moves down by what the row leaves below M, and the row is 2in deep. */
static bool native_table_quarter(litryn_font_opentype *fonts)
{
#define QUARTER_SOURCE(widths, row, cell) \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\page(p,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:2.5in,inset:0in)\n" \
    "}\n" \
    "\\story(s,through:[a]){\\table(stroke:none,column-widths:" widths \
    ",cell-inset:0in,align:start){" \
    "\\row" row "{Name | \\cell(" cell "){Turned on\\newline()its side to read}}}\n\nAfter.}\n"
    static const char *const sources[4] = {
        QUARTER_SOURCE("[1in,2in]", "", "fill:none"),
        QUARTER_SOURCE("[1in,1.5in]", "", "rotation:90deg"),
        QUARTER_SOURCE("[1in,1.5in]", "", "rotation:270deg"),
        QUARTER_SOURCE("[1in,1.5in]", "(min-height:2in)", "rotation:90deg,vertical-align:bottom")};
#undef QUARTER_SOURCE
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH;
    fixture f[4];
    litryn_vector svg[4];
    litryn_native_publication *publication[4] = {0};
    litryn_publishing *graph[4] = {0};
    litryn_text_display_view v[4];
    for (size_t k = 0; k < 4; ++k)
    {
        CHECK(edges_page_svg(fonts, sources[k], &svg[k], &publication[k], &graph[k], &f[k]));
        const litryn_native_presentation *child = NULL;
        CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication[k]), 0,
                                        &child) == LITRYN_OK &&
              child);
        CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v[k]) ==
              LITRYN_OK);
    }
    /* The upright cell's lines (those at 1.5in), their first line's top and widest advance. */
    const litryn_text_display_view *flat = &v[0];
    litryn_layout_unit flat_top = INT64_MAX, widest = 0;
    size_t flat_lines = 0;
    for (size_t i = 0; i < flat->line_count; ++i)
    {
        if (litryn_text_display_line_placed(flat, i)->inline_origin == 3 * in / 2 &&
            litryn_text_display_line_placed(flat, i)->block_start < in)
        {
            flat_top = litryn_text_display_line_placed(flat, i)->block_start < flat_top
                           ? litryn_text_display_line_placed(flat, i)->block_start
                           : flat_top;
            widest = litryn_text_display_line_placed(flat, i)->logical_inline_advance > widest
                         ? litryn_text_display_line_placed(flat, i)->logical_inline_advance
                         : widest;
            ++flat_lines;
        }
    }
    CHECK(flat_lines == 2 && flat_top == in / 4 && widest > in / 2 && widest < 3 * in / 2);
    for (size_t k = 1; k < 4; ++k)
    {
        const litryn_text_display_view *turned = &v[k];
        size_t turned_lines = 0;
        for (size_t i = 0; i < turned->line_count; ++i)
        {
            turned_lines += litryn_text_display_line_placed(turned, i)->turned;
            CHECK(litryn_text_display_line_placed(turned, i)->turn_measure ==
                  (litryn_text_display_line_placed(turned, i)->turned ? widest : 0));
        }
        CHECK(turned_lines == flat_lines);
        /* After the table: the row's depth below the frame's top, the measure or 2in. */
        const litryn_layout_unit depth = k == 3 ? 2 * in : widest;
        CHECK(litryn_text_display_line_placed(turned, turned->line_count - 1)->block_start ==
              in / 4 + depth);
        size_t a = 0, moved = 0;
        for (size_t i = 0; i < turned->draw_count; ++i)
        {
            const litryn_text_draw d = litryn_text_display_draw_at(turned, i);
            if (!litryn_text_display_line_placed(turned, d.geometry.line)->turned)
                continue;
            /* The flat cell's draws in order. */
            litryn_text_draw e;
            do
            {
                CHECK(a < flat->draw_count);
                e = litryn_text_display_draw_at(flat, a++);
            } while (litryn_text_display_line_placed(flat, e.geometry.line)->inline_origin !=
                         3 * in / 2 ||
                     litryn_text_display_line_placed(flat, e.geometry.line)->block_start >= in);
            const litryn_text_draw_style st = litryn_text_display_style_at(turned, d.style);
            const litryn_layout_unit u = e.geometry.inline_origin - 3 * in / 2;
            const litryn_layout_unit w = e.geometry.block_origin - flat_top;
            const litryn_layout_unit top = in / 4 + (k == 3 ? 2 * in - widest : 0);
            const litryn_layout_unit x = k != 2 ? 3 * in / 2 + w : 3 * in - w;
            const litryn_layout_unit y = k != 2 ? top + widest - u : top + u;
            if (d.geometry.inline_origin != x || d.geometry.block_origin != y)
                fprintf(stderr, "quarter %zu draw %zu: (%lld, %lld) want (%lld, %lld)\n", k, i,
                        (long long)d.geometry.inline_origin, (long long)d.geometry.block_origin,
                        (long long)x, (long long)y);
            CHECK(d.geometry.inline_origin == x && d.geometry.block_origin == y &&
                  st.axes[0] == 0 && st.axes[1] == (k != 2 ? -1 : 1) * (INT64_C(1) << 32));
            ++moved;
        }
        CHECK(moved > 15);
    }
    for (size_t k = 0; k < 4; ++k)
    {
        litryn_vector_destroy(&svg[k]);
        litryn_native_publication_destroy(publication[k]);
        litryn_publishing_destroy(graph[k]);
        destroy(&f[k]);
    }
    puts(
        "PASS a quarter- and a three-quarter-turned cell's glyphs stand turned along the widest of "
        "its lines, its row that deep, from the same text set upright; in a deeper row, aligned "
        "to its foot");
    return true;
}

/* A quarter-turned cell's measure under the terms the search measures a line by: justified, with
 * protrusion and a first indent (the cell's style's), of two paragraphs and a hard break. No turned
 * line ends but at a hard break or its paragraph's end, every turned line carries the cell's
 * measure, and the widest line needs exactly that measure: its advance (a line ending at a break
 * is neither stretched nor optically fitted) plus the first indent on its paragraph's first line.
 */
static bool native_table_quarter_terms(litryn_font_opentype *fonts)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt,align:justify,protrusion:true)\n"
        "\\style(indented,first-indent:0.25in)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:5in,height:5in,bleed:0in){\n"
        "  \\frame(a,x:0.5in,y:0.25in,width:4in,height:4.5in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a]){\\table(stroke:none,column-widths:[1in,1.5in],cell-inset:0in,align:"
        "start){"
        "\\row{Name | \\cell(rotation:90deg,style:indented){\"Turned, on its side.\"\\newline()to "
        "be read.\n\n"
        "A second paragraph, longer.}}}\n\nAfter.}\n";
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
    CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) == LITRYN_OK);
    const litryn_layout_unit indent = LITRYN_LAYOUT_ONE_INCH / 4;
    litryn_layout_unit measure = 0, widest = 0;
    size_t turned = 0;
    for (size_t i = 0; i < v.line_count; ++i)
    {
        const litryn_glyph_geometry_line l = litryn_text_display_line_at(&v, i);
        if (!l.turned)
        {
            continue;
        }
        ++turned;
        CHECK(l.turn_measure > 0 && (!measure || l.turn_measure == measure));
        measure = l.turn_measure;
        const bool first = !i || litryn_text_display_line_paragraph(&v, i - 1) != l.paragraph;
        const litryn_layout_unit needs = l.logical_inline_advance + (first ? indent : 0);
        if (needs > l.turn_measure)
            fprintf(stderr, "quarter terms: line %zu needs %lld of %lld\n", i, (long long)needs,
                    (long long)l.turn_measure);
        CHECK(needs <= l.turn_measure);
        widest = needs > widest ? needs : widest;
    }
    /* Two lines (the hard break), then the second paragraph's one. */
    CHECK(turned == 3);
    if (widest != measure)
        fprintf(stderr, "quarter terms: widest %lld, measure %lld\n", (long long)widest,
                (long long)measure);
    CHECK(widest == measure);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    puts("PASS a justified, protruding, first-indented quarter-turned cell's widest line needs "
         "exactly its measure, and none breaks but where written");
    return true;
}

/* A table in columns (LANGUAGE §8): in a two- and a three-column paginate and frame, the
 * three-column frame's columns rounding a unit apart, between and below span bands, and in a
 * balanced frame, its cells stand side by side, each a half of the column's measure wide from the
 * column's left (both cells' insets zero), the second cell's line no more than a unit from where
 * the narrowest column puts it. */
static bool native_table_columns(litryn_font_opentype *fonts)
{
#define COLUMNS_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:10pt,leading:13pt,space-before:0pt," \
    "space-after:0pt,align:start)\n" \
    "\\style(wide,span:all)\n"
#define COLUMNS_TABLE "\\table(stroke:none,cell-inset:0in){\\row{Alpha | Beta}}"
    static const char *const sources[] = {
        COLUMNS_HEAD "\\document(style:basic,size:a5,margin:18mm)\n"
                     "\\paginate(story,columns:2,gutter:6mm){Before.\n\n" COLUMNS_TABLE
                     "\n\nAfter.}\n",
        COLUMNS_HEAD "\\document(style:basic,size:a5,margin:17mm)\n"
                     "\\paginate(story,columns:3,gutter:0.1in){Before.\n\n" COLUMNS_TABLE
                     "\n\nAfter.}\n",
        COLUMNS_HEAD "\\document(style:basic)\n"
                     "\\page(p,width:5in,height:4in,bleed:0in){\n"
                     "  \\frame(a,x:0.5in,y:0.5in,width:3in,height:2in,inset:0in,columns:2,"
                     "gutter:0.25in)\n}\n"
                     "\\story(s,through:[a]){Before.\n\n" COLUMNS_TABLE "\n\nAfter.}\n",
        COLUMNS_HEAD "\\document(style:basic)\n"
                     "\\page(p,width:5in,height:4in,bleed:0in){\n"
                     "  \\frame(a,x:0.5in,y:0.5in,width:3in,height:2in,inset:0in,columns:3,"
                     "gutter:0.1in)\n}\n"
                     "\\story(s,through:[a]){Before.\n\n" COLUMNS_TABLE "\n\nAfter.}\n",
        COLUMNS_HEAD "\\document(style:basic)\n"
                     "\\page(p,width:5in,height:4in,bleed:0in){\n"
                     "  \\frame(a,x:0.5in,y:0.5in,width:3in,height:2in,inset:0in,columns:2,"
                     "gutter:0.25in)\n}\n"
                     "\\story(s,through:[a]){\\block(wide){Title.}\n\nBefore.\n\n" COLUMNS_TABLE
                     "\n\n\\block(wide){Between.}\n\n" COLUMNS_TABLE "\n\nAfter.}\n",
        COLUMNS_HEAD "\\document(style:basic)\n"
                     "\\page(p,width:5in,height:4in,bleed:0in){\n"
                     "  \\frame(a,x:0.5in,y:0.5in,width:3in,height:2in,inset:0in,columns:3,"
                     "gutter:0.1in,column-balance:true)\n}\n"
                     "\\story(s,through:[a]){One.\n\nTwo.\n\nThree.\n\n" COLUMNS_TABLE
                     "\n\nAfter.}\n",
    };
#undef COLUMNS_HEAD
#undef COLUMNS_TABLE
    for (size_t k = 0; k < sizeof(sources) / sizeof(sources[0]); ++k)
    {
        fixture f;
        litryn_vector svg;
        litryn_native_publication *publication = NULL;
        litryn_publishing *graph = NULL;
        if (!edges_page_svg(fonts, sources[k], &svg, &publication, &graph, &f))
            fprintf(stderr, "table in columns, case %zu: refused\n", k);
        CHECK(publication);
        const litryn_native_presentation *child = NULL;
        CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication), 0, &child) ==
                  LITRYN_OK &&
              child);
        litryn_text_display_view v;
        CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) == LITRYN_OK &&
              v.framed);
        size_t rows = 0;
        for (size_t i = 0; i + 1 < v.line_count; ++i)
        {
            const litryn_line_box box = litryn_text_display_line_box(&v, i);
            if (litryn_text_display_line_placed(&v, i)->block_start !=
                    litryn_text_display_line_placed(&v, i + 1)->block_start ||
                box.left != litryn_text_display_line_box(&v, i + 1).left)
            {
                continue;
            }
            /* Alpha at its column's left, Beta half the table's width on. */
            const litryn_layout_unit half = child->table_measure / 2;
            const litryn_layout_unit step =
                litryn_text_display_line_placed(&v, i + 1)->inline_origin -
                litryn_text_display_line_placed(&v, i)->inline_origin;
            CHECK(litryn_text_display_line_placed(&v, i)->inline_origin == box.left &&
                  step >= half - 1 && step <= half + 1 &&
                  child->table_measure <= box.right - box.left &&
                  box.right - box.left - child->table_measure <= 1);
            ++rows;
            ++i;
        }
        if (rows != (k == 4 ? 2u : 1u))
            fprintf(stderr, "table in columns, case %zu: %zu rows side by side\n", k, rows);
        CHECK(rows == (k == 4 ? 2u : 1u));
        litryn_vector_destroy(&svg);
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph);
        destroy(&f);
    }
    puts("PASS a table in two and three columns of paginates and frames, columns a unit apart, "
         "between span bands and in a balanced frame");
    return true;
}

/* A table's rows move (LANGUAGE §8): a row that does not fit what is left of frame a moves to
 * frame b's top, the rest of the table with it, its first row kept with a caption before it, or
 * when only its row's least height overflows; one taller than every frame is overset, and so is
 * what follows it. Lines are 18pt (0.25in); frame a holds four, from 0.25in, frame b from 1.5in. */
static bool native_table_moves(litryn_font_opentype *fonts)
{
#define MOVES_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\page(p,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:1in,inset:0in)\n" \
    "  \\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0in)\n" \
    "}\n" \
    "\\story(s,through:[a,b]){One.\n\nTwo.\n\nThree.\n\n"
#define BALANCE_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\page(p,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:2in,inset:0in,columns:2,gutter:0.5in," \
    "column-balance:true)\n" \
    "}\n" \
    "\\story(s,through:[a]){One.\n\nTwo.\n\n"
#define SPLIT_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\style(two,split:2,split-gutter:0.25in)\n" \
    "\\page(p,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:2in,inset:0in,columns:2,gutter:0.5in," \
    "column-balance:true)\n" \
    "}\n" \
    "\\story(s,through:[a]){"

    static const standing_lines cases[] = {
        /* The table breaks between its rows: the first fits in frame a, the second does not. */
        {MOVES_HEAD "\\table(keep-together:false,stroke:none,cell-inset:0in){\\row{A | B}\n\\row{C "
                    "| D}}\n\nAfter.}\n",
         8,
         {1, 2, 3, 4, 4, 6, 6, 7}},
        {MOVES_HEAD "\\table(keep-together:false,stroke:none,cell-inset:0in){\\caption(space-"
                    "before:0pt,space-after:"
                    "0pt){Cap.}\n\\row{A | B}\n\\row{C | D}}\n\n"
                    "After.}\n",
         9,
         {1, 2, 3, 6, 7, 7, 8, 8, 9}},
        {MOVES_HEAD
         "\\table(stroke:none,cell-inset:0in){\\row(min-height:0.5in){A | B}}\n\nAfter.}\n",
         6,
         {1, 2, 3, 6, 6, 8}},
        /* Taller than every frame: at the top of the next, over its foot; no frame after it. */
        {MOVES_HEAD
         "\\table(stroke:none,cell-inset:0in){\\row(min-height:1.5in){A | B}}\n\nAfter.}\n",
         5,
         {1, 2, 3, 6, 6}},
        /* Balanced columns (column-balance): plain lines balance, a table's stay as placed. */
        {BALANCE_HEAD "A.\n\nB.\n\nAfter.}\n", 5, {1, 2, 3, 1, 2}},
        {BALANCE_HEAD "\\table(stroke:none,cell-inset:0in){\\row{A | B}}\n\nAfter.}\n",
         5,
         {1, 2, 3, 3, 4}},
        /* A split paragraph's lanes, then a table's cells, each side by side, unbalanced. */
        {SPLIT_HEAD "\\block(two){A\\newline()B\\newline()C\\newline()D}\n\n"
                    "\\table(stroke:none,cell-inset:0in){\\row{E | F}}\n\nAfter.}\n",
         7,
         {1, 2, 1, 2, 3, 3, 4}},
    };

#undef MOVES_HEAD
#undef BALANCE_HEAD
#undef SPLIT_HEAD
    CHECK(lines_stand(fonts, "a table's rows moved", cases, sizeof(cases) / sizeof(cases[0])));
    puts("PASS a table's row that does not fit moves to the next frame, with its caption; one "
         "taller than every frame stands alone at its top");
    return true;
}

/* A story through frames that stand against its order on their pages has its tables' fills and
 * rules in them as one that follows it has: its lines are numbered by page, its tables by text. */
static bool native_table_frames_turned(litryn_font_opentype *fonts)
{
    static const char *const through[] = {"a,b", "b,a"};
    for (size_t k = 0; k < 2; ++k)
    {
        char source[1024];
        const int n = snprintf(
            source, sizeof(source),
            "\\let(ink:(r:30,g:60,b:90),sand:(r:222,g:203,b:164))\n"
            "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
            "space-after:0pt)\n\\document(style:basic)\n"
            "\\page(p,width:4in,height:2in){\\frame(a,x:0.5in,y:0.25in,width:3in,height:1in)}\n"
            "\\page(q,width:4in,height:2in){\\frame(b,x:0.5in,y:0.25in,width:3in,height:1in)}\n"
            "\\story(s,through:[%s]){\\table(fill:sand,stroke:ink,cell-inset:0in){\\row{A | B}}\n\n"
            "One.\n\nTwo.\n\nThree.\n\n"
            "\\table(fill:sand,stroke:ink,cell-inset:0in){\\row{C | D}}\n\nAfter.}\n",
            through[k]);
        CHECK(n > 0 && (size_t)n < sizeof(source));
        fixture f;
        litryn_vector first;
        litryn_native_publication *publication = NULL;
        litryn_publishing *graph = NULL;
        CHECK(edges_page_svg(fonts, source, &first, &publication, &graph, &f));
        litryn_vector second;
        litryn_text_svg_work work;
        CHECK(litryn_native_scene_svg_page(litryn_native_publication_scene(publication),
                                           litryn_allocator_system(), 1, svg_limits(), &second,
                                           &work) == LITRYN_OK);
        CHECK(scene_occurrences(&first, "fill=\"#decba4\"") == 1 &&
              scene_occurrences(&second, "fill=\"#decba4\"") == 1 &&
              scene_occurrences(&first, "stroke=\"#1e3c5a\"") == 1 &&
              scene_occurrences(&second, "stroke=\"#1e3c5a\"") == 1);
        litryn_vector_destroy(&first);
        litryn_vector_destroy(&second);
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph);
        destroy(&f);
    }
    puts("PASS a story through frames against their order paints its tables' fills and rules");
    return true;
}

/* A table takes its room to its last row's foot, below its lines: its cells' lower inset, or its
 * row's least height. A frame's text is aligned by it, a footnote stands under it, and a paragraph
 * across the columns stands under the lowest, the footer rows repeated below a part of the table
 * that goes on counted. */
static bool native_table_feet(litryn_font_opentype *fonts)
{
#define FEET_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\page(p,width:4in,height:3.5in,bleed:0in){\\frame(a,x:0.5in,y:0.25in,width:3in,inset:0in,"
#define FEET_INSET "stroke:none,cell-inset:(top:0in,right:0in,bottom:0.25in,left:0in)"
    static const standing_lines cases[] = {
        /* Aligned to the frame's foot, from 0.25in to 2.25in, and to its middle. */
        {FEET_HEAD "height:2in,vertical-align:bottom)}\n\\story(s,through:[a]){One.\n\n"
                   "\\table(" FEET_INSET "){\\row{A | B}}}\n",
         3,
         {6, 7, 7}},
        {FEET_HEAD "height:1.75in,vertical-align:center)}\n\\story(s,through:[a]){One.\n\n"
                   "\\table(" FEET_INSET "){\\row{A | B}}}\n",
         3,
         {3, 4, 4}},
        {FEET_HEAD "height:2in,vertical-align:bottom)}\n\\story(s,through:[a]){One.\n\n"
                   "\\table(stroke:none,cell-inset:0in){\\row(min-height:0.5in){A | B}}}\n",
         3,
         {6, 7, 7}},
        /* Three rows of half an inch and the footer row repeated below them in the first column,
         * the last row and the footer row in the second. */
        {FEET_HEAD "height:2in,columns:2,gutter:0.5in)}\n\\story(s,through:[a]){"
                   "\\table(keep-together:false,stroke:none,cell-inset:0in,footer-rows:1){"
                   "\\row(min-height:0.5in){A | B}\n\\row(min-height:0.5in){C | D}\n"
                   "\\row(min-height:0.5in){E | F}\n\\row(min-height:0.5in){G | H}\n"
                   "\\row{Y | Z}}\n\n\\block(span:all){After.}}\n",
         11,
         {1, 1, 3, 3, 5, 5, 1, 1, 3, 3, 8}},
        /* The header row, two rows and the footer row fill each column exactly. */
        {FEET_HEAD
         "height:1in,columns:2,gutter:0.5in)\n"
         "\\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0in,columns:2,"
         "gutter:0.5in)}\n\\story(s,through:[a,b]){"
         "\\table(keep-together:false,stroke:none,cell-inset:0in,header-rows:1,footer-rows:1){"
         "\\row{H | I}\n\\row{A | B}\n\\row{C | D}\n\\row{E | F}\n\\row{G | K}\n"
         "\\row{Y | Z}}\n\n\\block(span:all){After.}}\n",
         13,
         {1, 1, 2, 2, 3, 3, 2, 2, 3, 3, 4, 4, 6}},
        /* Two of a note's six lines under the row, after its number, four in the next frame. */
        {FEET_HEAD "height:1.25in)\n"
                   "\\frame(b,x:0.5in,y:1.75in,width:3in,height:1.25in,inset:0in)}\n"
                   "\\story(s,through:[a,b]){\\table(keep-together:false," FEET_INSET
                   "){\\row{A\\footnote{1\\newline()2"
                   "\\newline()3\\newline()4\\newline()5\\newline()6} | B}}}\n",
         9,
         {1, 1, 4, 4, 5, 8, 9, 10, 11}},
    };

#undef FEET_INSET
#undef FEET_HEAD
    CHECK(lines_stand(fonts, "a table's foot", cases, sizeof(cases) / sizeof(cases[0])));
    puts("PASS a table's last row ends below its lines where its cells' inset or its least height "
         "does: what aligns a frame's text, a footnote and a paragraph across the columns stand "
         "by it");
    return true;
}

/* A paragraph shorter than its drop cap takes the cap's lines (LANGUAGE "Drop caps"): a frame's
 * text is aligned by them, and a note, the next paragraph and one across the columns stand under
 * them; a row is as deep in a table, its fill and the footer row repeated below it with it; a box
 * holds them, and the rule beside its column reaches their foot. */
static bool native_short_caps(litryn_font_opentype *fonts)
{
#define CAPS_HEAD \
    "\\let(sand:(r:222,g:203,b:164))\n" \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,align:start)\n" \
    "\\document(style:basic)\n"
#define CAPS_PAGE \
    CAPS_HEAD \
    "\\page(p,width:4in,height:3.5in,bleed:0in){\\frame(a,x:0.5in,y:0.25in,width:3in,inset:0in,"
    static const standing_lines cases[] = {
        {CAPS_PAGE "height:2in)}\n\\story(s,through:[a]){\\block(drop-cap:3){A}\n\nAfter.}\n",
         2,
         {1, 4}},
        {CAPS_PAGE "height:2in,vertical-align:bottom)}\n\\story(s,through:[a]){One.\n\n"
                   "\\block(drop-cap:3){A}}\n",
         2,
         {5, 6}},
        {CAPS_PAGE "height:2in,vertical-align:bottom)}\n\\story(s,through:[a]){One.\n\n"
                   "\\table(stroke:none,cell-inset:0in){\\row{\\cell(drop-cap:3){A} | B}}}\n",
         3,
         {5, 6, 6}},
        {CAPS_PAGE "height:2in,columns:2,gutter:0.5in)}\n\\story(s,through:[a]){"
                   "\\block(drop-cap:3){A}\n\n\\block(span:all){After.}}\n",
         2,
         {1, 4}},
        /* A band the row in it leaves unbalanced. */
        {CAPS_PAGE
         "height:2in,columns:2,gutter:0.5in)}\n\\story(s,through:[a]){"
         "\\block(drop-cap:3){A}\n\n\\block(break-before:column){B}\n\n"
         "\\table(stroke:none,cell-inset:0in){\\row{C | D}}\n\n\\block(span:all){After.}}\n",
         5,
         {1, 1, 2, 2, 4}},
        /* At its column's top with its caption, and at its foot. */
        {CAPS_PAGE "height:2in)}\n\\story(s,through:[a]){One.\n\n"
                   "\\figure(anchor:top){\\rectangle(width:1in,height:0.25in)"
                   "\\caption(drop-cap:3,space-before:0pt,space-after:0pt){A}}\n\nAfter.}\n",
         4,
         {5, 1, 2, 6}},
        {CAPS_PAGE "height:2in)}\n\\story(s,through:[a]){One.\n\n"
                   "\\figure(anchor:bottom){\\rectangle(width:1in,height:0.25in)"
                   "\\caption(drop-cap:3,space-before:0pt,space-after:0pt){A}}\n\nAfter.}\n",
         4,
         {1, 5, 6, 2}},
        /* Down both rows it spans, the second as much deeper. */
        {CAPS_PAGE "height:2in)}\n\\story(s,through:[a]){\\table(stroke:none,cell-inset:0in){"
                   "\\row{\\cell(row-span:2,drop-cap:3){A} | B}\n\\row{C}\n\\row{D | E}}}\n",
         5,
         {1, 1, 2, 4, 4}},
    };

#undef CAPS_PAGE
    CHECK(lines_stand(fonts, "a short paragraph's drop cap", cases,
                      sizeof(cases) / sizeof(cases[0])));
    static const char source[] = CAPS_HEAD
        "\\page(p,width:8in,height:5in,bleed:0in){\n"
        "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:1.75in,inset:0in)\n"
        "  \\frame(b,x:0.5in,y:2.25in,width:3in,height:1.75in,inset:0in)\n"
        "  \\frame(c,x:4in,y:0.25in,width:3in,height:1.75in,inset:0in)\n"
        "  \\frame(d,x:4in,y:2.25in,width:3in,height:1.75in,inset:0in,columns:2,gutter:0.5in,"
        "column-rule:black)\n"
        "}\n"
        "\\story(s,through:[a,b]){\\table(keep-together:false,stroke:none,cell-inset:0in,fill:sand,"
        "footer-rows:1){"
        "\\row{\\cell(drop-cap:3){A} | B}\n\\row{\\cell(drop-cap:3){C} | D}\n"
        "\\row{\\cell(drop-cap:3){E} | F}\n\\row{Y | Z}}}\n"
        "\\story(t,through:[c]){\\block(drop-cap:3,fill:sand,inset:0pt){A}\n\nAfter.}\n"
        "\\story(u,through:[d]){\\block(drop-cap:3){A}\n\n\\block(break-before:column){B}}\n";
#undef CAPS_HEAD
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
    CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) == LITRYN_OK);
    const litryn_layout_unit q = LITRYN_LAYOUT_ONE_INCH / 4;
    static const long long tops[8] = {1, 1, 4, 4, 9, 9, 12, 12};
    CHECK(v.line_count == 8);
    for (size_t i = 0; i < 8; ++i)
    {
        CHECK(litryn_text_display_line_placed(&v, i)->block_start == tops[i] * q);
    }
    /* The footer row again under frame a's two rows of three lines. */
    const litryn_native_table_repeat *r = child->table_repeats.data;
    CHECK(child->table_repeats.length == 2);
    for (size_t k = 0; k < 2; ++k)
    {
        if (tops[r[k].line] * q + r[k].block_offset != 7 * q)
            fprintf(stderr, "a footer row under a drop cap: line %zu moved by %lld\n", r[k].line,
                    (long long)r[k].block_offset);
        CHECK(r[k].after && tops[r[k].line] * q + r[k].block_offset == 7 * q);
    }
    /* Each part's fill, to its footer row's foot; the box; the rule. */
    static const char *const paths[] = {
        "\" d=\"M 0.500000000 0.250000000 L 3.500000000 0.250000000 L 3.500000000 2.000000000 ",
        "\" d=\"M 0.500000000 2.250000000 L 3.500000000 2.250000000 L 3.500000000 3.250000000 ",
        "\" d=\"M 4.000000000 0.250000000 L 7.000000000 0.250000000 L 7.000000000 1.000000000 ",
        " d=\"M 5.500000000 2.250000000 L 5.500000000 3.000000000"};
    for (size_t k = 0; k < sizeof(paths) / sizeof(paths[0]); ++k)
    {
        if (scene_occurrences(&svg, paths[k]) != 1)
            fprintf(stderr, "a short paragraph's drop cap: no path %s\n", paths[k]);
        CHECK(scene_occurrences(&svg, paths[k]) == 1);
    }
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    puts(
        "PASS a paragraph shorter than its drop cap takes the cap's lines: under it in a frame and "
        "a row, in its table's fill and repeated footer row, its box and the rule beside it");
    return true;
}

/* A split paragraph in a cell (LANGUAGE §4) has its lanes' top where the cell sets them: moved
 * with the cell's alignment, in a row or in the rows it spans, and as deep as those rows are then.
 * Lines are 18pt (0.25in), from 0.25in. */
static bool native_table_lanes(litryn_font_opentype *fonts)
{
#define LANES_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\style(two,split:2,split-gutter:0.25in)\n" \
    "\\page(p,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:2.5in,inset:0in)\n" \
    "}\n" \
    "\\story(s,through:[a]){\\table(stroke:none,cell-inset:0in){"
#define LANES "\\block(two){A\\newline()B\\newline()C}"
    static const standing_lines cases[] = {
        /* A, B, C, then the four lines beside them: at the foot, then in the middle. */
        {LANES_HEAD "\\row{\\cell(vertical-align:bottom){" LANES
                    "} | u\\newline()v\\newline()w\\newline()x}}}\n",
         7,
         {3, 4, 3, 1, 2, 3, 4}},
        {LANES_HEAD "\\row{\\cell(vertical-align:center){" LANES
                    "} | u\\newline()v\\newline()w\\newline()x}}}\n",
         7,
         {2, 3, 2, 1, 2, 3, 4}},
        /* Below a line of its cell's own, over the two rows of u and v; p and q follow. */
        {LANES_HEAD "\\row{\\cell(row-span:2){One\n\n" LANES "} | u}\n\\row{v}\n\\row{p | q}}}\n",
         8,
         {1, 2, 3, 2, 1, 2, 4, 4}},
        {LANES_HEAD "\\row{u | \\cell(row-span:2){" LANES "}}\n\\row{v}\n\\row{p | q}}}\n",
         7,
         {1, 1, 2, 1, 2, 3, 3}},
        /* At the foot of the four lines its two rows are deep. */
        {LANES_HEAD "\\row{\\cell(row-span:2,vertical-align:bottom){" LANES
                    "} | u\\newline()v}\n\\row{w\\newline()x}\n\\row{p | q}}}\n",
         9,
         {3, 4, 3, 1, 2, 3, 4, 5, 5}},
    };

#undef LANES
#undef LANES_HEAD
    CHECK(lines_stand(fonts, "lanes in a cell", cases, sizeof(cases) / sizeof(cases[0])));
    puts("PASS a split paragraph in a table's cell: its lanes move with the cell's alignment, and "
         "stand in the rows it spans");
    return true;
}

/* Where a story's lines go by the rule of LANGUAGE §8, worked out apart from layout: regions
 * a (1in), b (1in) on page 1 and c (1.5in) on page 2, in quarters of an inch (one 18pt line); a
 * group (a paragraph's line, or rows kept together: header rows with the first body row, the last
 * body row with the footer rows) stands where the last one ended when it fits there, else at the
 * top of the first region it fits from its top, else it and all that follows are overset. A body
 * row group opening another region than the row before continues the table: it stands below the
 * header rows' extent, repeated there. Once the table has broken, every body row ends the footer
 * rows' extent above its region's end, where they are repeated: the table is placed again holding
 * that back; not one that opens in the last region, past which none stand again. Every region holds
 * the header, footer and a body row. Each row's first cell holds its `heights[k]` lines, its second
 * cell one. Kept `together`, all rows are one group where they fit where the table opens or at the
 * next region's top, and else four body rows or more keep the first two and the last two together,
 * where those fit so; *seen says what of this came about. */
typedef struct table_break_line
{
    long long top;
    size_t page;
} table_break_line;

enum
{
    TABLE_BREAK_STAYS = 1,      /* All rows stand where the table opens, */
    TABLE_BREAK_MOVES = 2,      /* or in the next region. */
    TABLE_BREAK_PAIR_MOVES = 4, /* Two rows go on to the next region together, */
    TABLE_BREAK_PAIR_PARTS = 8  /* or part, as that does not hold them. */
};

static const long long table_break_extents[] = {4, 4, 6};

/* Whether rows [from, to) fit in a region from `at` down. */
static bool table_break_fits(const unsigned *heights, size_t rows, unsigned header, unsigned footer,
                             long long reserve, const size_t row[2], long long at, size_t region)
{
    bool fits = region < 3;
    reserve = !row[0] && region == 2 ? 0 : reserve;
    for (size_t k = row[0]; fits && k < row[1]; ++k)
    {
        at += heights[k];
        fits = at <= table_break_extents[region] - (k >= header && k + footer < rows ? reserve : 0);
    }
    return fits;
}

static size_t table_break_place(size_t prefix, const unsigned *heights, size_t rows,
                                unsigned header, unsigned footer, bool together, long long reserve,
                                table_break_line *out, size_t *parts, bool *continued,
                                unsigned *seen)
{
    static const long long tops[] = {1, 6, 1};
    const long long *const extents = table_break_extents;
    static const size_t pages[] = {0, 0, 1};
    size_t region = 0, n = 0, last_region = SIZE_MAX, row_region = SIZE_MAX;
    long long used = 0, repeated = 0;
    bool overset = false;
    *parts = 0;
    *continued = false;
    for (size_t k = 0; k < header; ++k)
    {
        repeated += heights[k];
    }
    /* Groups: prefix paragraphs, then rows [from, to), then After. */
    size_t group_rows[16][2];
    size_t leads[16]; /* What of a pair stays with what is before it in its group, else 0. */
    size_t groups = 0;
    const bool pairs = together && rows - header - footer >= 4;
    for (size_t k = 0; k < rows;)
    {
        size_t to = k + 1;
        if (k < header)
        {
            to = header < rows ? header + 1 : rows; /* Header rows and the first body row. */
        }
        if (footer && to < rows && to + footer >= rows)
        {
            to = rows; /* The last body row and the footer rows. */
        }
        leads[groups] = 0;
        if (pairs && (k == 0 || k + footer + 2 == rows))
        {
            leads[groups] = k ? k + 1 : header + 1u;
            to = k ? rows : header + 2u;
        }
        group_rows[groups][0] = k;
        group_rows[groups++][1] = to;
        k = to;
    }
    for (size_t g = 0; g < prefix + groups + 1 && !overset; ++g)
    {
        const bool table = g >= prefix && g < prefix + groups;
        if (together && g == prefix)
        {
            const size_t all[2] = {0, rows};
            const bool full = used == extents[region];
            const size_t at = region + full;
            const bool stays =
                table_break_fits(heights, rows, header, footer, 0, all, full ? 0 : used, at);
            const bool moves = !stays && !full && used &&
                               table_break_fits(heights, rows, header, footer, 0, all, 0, at + 1);
            if (stays || moves)
            {
                *seen |= stays ? TABLE_BREAK_STAYS : TABLE_BREAK_MOVES;
                groups = 1;
                group_rows[0][1] = rows;
                leads[0] = 0;
            }
        }
        const size_t from = table ? group_rows[g - prefix][0] : 0;
        for (;;)
        {
            if (used == extents[region])
            {
                used = 0;
                overset = ++region == 3;
            }
            if (overset)
            {
                break;
            }
            long long at = used;
            const bool continues = table && from >= header && from > 0 && region != row_region;
            if (continues)
            {
                at = repeated;
            }
            if (table ? table_break_fits(heights, rows, header, footer, reserve,
                                         group_rows[g - prefix], at, region)
                      : used + 1 <= extents[region])
            {
                *continued |= continues;
                used = at;
                break;
            }
            const size_t lead = table ? leads[g - prefix] : 0;
            if (lead)
            {
                /* A pair, of which the first row stands here. */
                size_t *const pair = group_rows[g - prefix];
                const size_t first[2] = {from, lead};
                if (table_break_fits(heights, rows, header, footer, reserve, first, at, region))
                {
                    if (!used || !table_break_fits(heights, rows, header, footer, reserve, pair,
                                                   from ? repeated : 0, region + 1))
                    {
                        *seen |= TABLE_BREAK_PAIR_PARTS;
                        const size_t after = g - prefix + 1;
                        memmove(group_rows + after + 1, group_rows + after,
                                (groups - after) * sizeof(*group_rows));
                        memmove(leads + after + 1, leads + after,
                                (groups - after) * sizeof(*leads));
                        ++groups;
                        group_rows[after][0] = lead;
                        group_rows[after][1] = pair[1];
                        leads[after] = leads[after - 1] = 0;
                        pair[1] = lead;
                        continue;
                    }
                    *seen |= TABLE_BREAK_PAIR_MOVES;
                }
            }
            used = 0;
            overset = ++region == 3;
            if (overset)
            {
                break;
            }
        }
        if (overset)
        {
            break;
        }
        if (!table)
        {
            out[n++] = (table_break_line){tops[region] + used, pages[region]};
            ++used;
            continue;
        }
        *parts += region != last_region;
        last_region = row_region = region;
        reserve = !from && region == 2 ? 0 : reserve;
        for (size_t k = from; k < group_rows[g - prefix][1]; ++k)
        {
            for (unsigned l = 0; l < heights[k]; ++l)
            {
                out[n++] = (table_break_line){tops[region] + used + l, pages[region]};
            }
            out[n++] = (table_break_line){tops[region] + used, pages[region]};
            used += heights[k];
        }
    }
    return n;
}

static size_t table_break_oracle(size_t prefix, const unsigned *heights, size_t rows,
                                 unsigned header, unsigned footer, bool together,
                                 table_break_line *out, size_t *parts, unsigned *seen)
{
    long long footers = 0;
    for (size_t k = rows - footer; k < rows; ++k)
    {
        footers += heights[k];
    }
    bool continued = false;
    size_t n = table_break_place(prefix, heights, rows, header, footer, together, 0, out, parts,
                                 &continued, seen);
    if (continued && footers)
    {
        n = table_break_place(prefix, heights, rows, header, footer, together, footers, out, parts,
                              &continued, seen);
    }
    return n;
}

/* A table breaks between rows across frames and pages, or stays whole (LANGUAGE §8): every
 * placement of tables of nine rows to three, of one line to three, after zero to five paragraphs,
 * with and without a header and a footer row, kept together or not, against table_break_oracle;
 * each part is painted as a table of its own. */
static bool native_table_breaks(litryn_font_opentype *fonts)
{
    static const struct
    {
        unsigned rows, heights[9];
    } shapes[] = {{9, {1, 1, 2, 1, 1, 2, 1, 1, 1}}, {5, {1, 1, 2, 1, 1}},    {3, {1, 2, 1}},
                  {6, {1, 2, 2, 1, 2, 1}},          {6, {1, 3, 3, 1, 3, 1}}, {5, {1, 1, 2, 2, 3}}};

    static const char *const lines[] = {"", "\\newline()more", "\\newline()more\\newline()more"};
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH;
    size_t split = 0, overset = 0; /* Cases of three parts, and of rows overset. */
    unsigned seen = 0;
    for (unsigned variant = 0; variant < 4 * (sizeof(shapes) / sizeof(shapes[0])); ++variant)
    {
        const unsigned *const shape = shapes[variant / 4].heights;
        const size_t rows = shapes[variant / 4].rows;
        const bool together = variant % 2;
        const unsigned header = variant / 2 % 2;
        for (unsigned footer = 0; footer < 2; ++footer)
        {
            for (size_t prefix = 0; prefix < 6; ++prefix)
            {
                char source[2048];
                int at = snprintf(source, sizeof(source),
                                  "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,"
                                  "space-before:0pt,space-after:0pt,align:start)\n"
                                  "\\document(style:basic)\n"
                                  "\\page(p,width:4in,height:3in,bleed:0in){\n"
                                  "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:1in,inset:0in)\n"
                                  "  \\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0in)\n"
                                  "}\n"
                                  "\\page(q,width:4in,height:3in,bleed:0in){\n"
                                  "  \\frame(c,x:0.5in,y:0.25in,width:3in,height:1.5in,inset:0in)\n"
                                  "}\n"
                                  "\\story(s,through:[a,b,c]){");
                for (size_t k = 0; k < prefix; ++k)
                {
                    at += snprintf(source + at, sizeof(source) - (size_t)at, "P%zu.\n\n", k);
                }
                at += snprintf(source + at, sizeof(source) - (size_t)at,
                               "\\table(cell-inset:0in,stroke:(top:none,bottom:none,left:black),"
                               "header-rows:%u,"
                               "footer-rows:%u%s){",
                               header, footer, together ? "" : ",keep-together:false");
                size_t lines_all = prefix + 1;
                for (size_t k = 0; k < rows; ++k)
                {
                    at += snprintf(source + at, sizeof(source) - (size_t)at, "\\row{R%zu%s | x}\n",
                                   k, lines[shape[k] - 1]);
                    lines_all += shape[k] + 1;
                }
                snprintf(source + at, sizeof(source) - (size_t)at, "}\n\nAfter.}\n");
                table_break_line want[64];
                size_t parts = 0;
                const size_t count = table_break_oracle(prefix, shape, rows, header, footer,
                                                        together, want, &parts, &seen);
                fixture f;
                litryn_vector svg;
                litryn_native_publication *publication = NULL;
                litryn_publishing *graph = NULL;
                CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
                const litryn_native_presentation *child = NULL;
                CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication), 0,
                                                &child) == LITRYN_OK &&
                      child);
                litryn_text_display_view v;
                CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) ==
                      LITRYN_OK);
                bool same = v.line_count == count;
                for (size_t i = 0; same && i < count; ++i)
                {
                    same = litryn_text_display_line_placed(&v, i)->block_start ==
                               want[i].top * in / 4 &&
                           litryn_text_display_line_page(&v, i) == want[i].page;
                }
                if (!same)
                {
                    fprintf(stderr,
                            "table break of %zu rows, together %d header %u footer %u prefix %zu: "
                            "%zu lines, %zu\n",
                            rows, together, header, footer, prefix, v.line_count, count);
                    for (size_t i = 0; i < v.line_count || i < count; ++i)
                        fprintf(
                            stderr, "  line %zu: page %zu top %lld, want page %zu top %lld\n", i,
                            i < v.line_count ? litryn_text_display_line_page(&v, i) : SIZE_MAX,
                            i < v.line_count
                                ? (long long)(litryn_text_display_line_placed(&v, i)->block_start *
                                              4 / in)
                                : -1LL,
                            i < count ? want[i].page : SIZE_MAX, i < count ? want[i].top : -1LL);
                }
                CHECK(same);
                /* One part a column its placed rows stand in, each painted from its first line. */
                const size_t anchors = child->table_parts.length;
                if (anchors != parts)
                    fprintf(stderr, "table break header %u footer %u prefix %zu: %zu parts, %zu\n",
                            header, footer, prefix, anchors, parts);
                CHECK(anchors == parts);
                split += parts == 3;
                overset += count < lines_all;
                litryn_vector_destroy(&svg);
                litryn_native_publication_destroy(publication);
                litryn_publishing_destroy(graph);
                destroy(&f);
            }
        }
    }
    CHECK(split && overset && seen == 15);
    puts("PASS a table that fits stays whole where it opens or in the next column; else, and where "
         "it may break, it breaks between rows across frames and pages, header rows with the first "
         "body row and the last with footer rows, two and two where it is to stay whole");
    return true;
}

/* Repeated rows' limits (LANGUAGE §8): where no column a row can go on to has room for it between
 * the header and footer rows, the part of the table it stands in is set without them, told at the
 * first row of the first such part (problem TABLE_ROWS); a header row taller than its column runs
 * over that column's foot (problem COLUMN_ROOM). No row is left out, and none is painted again. A
 * row whose cells' top inset fits what is left of frame a but not its line opens at frame b's top
 * (its floor), as placement requires. */
static bool native_table_repeat_limits(litryn_font_opentype *fonts)
{
#define LIMITS_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\style(plain,font-weight:400,stroke:none)\n" \
    "\\page(p,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:1in,inset:0in)\n" \
    "  \\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0in)\n" \
    "}\n"
#define LIMITS_TABLE \
    LIMITS_HEAD \
    "\\story(s,through:[a,b]){\\table(keep-together:false,stroke:none,cell-inset:0in,header-rows:" \
    "1,header-style:plain"

    static const struct
    {
        const char *source;
        litryn_publishing_hint hint;
        const char *at; /* Where the problem is. */
        size_t lines;
        long long tops[12]; /* Each line's, in quarters of an inch. */
    } cases[] = {
        {LIMITS_TABLE "){\\row{H0\\newline()1\\newline()2\\newline()3\\newline()4 | h}\n"
                      "\\row{A | B}}}\n",
         LITRYN_PUBLISHING_HINT_COLUMN_ROOM,
         "H0",
         8,
         {1, 2, 3, 4, 5, 1, 6, 6}},
        {LIMITS_TABLE ",footer-rows:1){\\row{H0\\newline()1 | h}\n\\row{A | B}\n\\row{C | D}\n"
                      "\\row{E | F}\n\\row{G\\newline()g | f}}}\n",
         LITRYN_PUBLISHING_HINT_TABLE_ROWS,
         "A | B",
         12,
         {1, 2, 1, 3, 3, 4, 4, 6, 6, 7, 8, 7}},
        {LIMITS_TABLE "){\\row{H0\\newline()1 | h}\n\\row{A | B}\n"
                      "\\row{C\\newline()c\\newline()c | D}\n\\row{E | F}}}\n",
         LITRYN_PUBLISHING_HINT_TABLE_ROWS,
         "C\\newline",
         11,
         {1, 2, 1, 3, 3, 6, 7, 8, 6, 9, 9}},
    };

#undef LIMITS_TABLE
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH;
    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); ++k)
    {
        fixture f;
        litryn_publishing_report graph;
        litryn_document_report document;
        litryn_native_presentation p;
        litryn_native_report report;
        litryn_result result;
        CHECK(split_capture(fonts, cases[k].source, &f, &graph, &document, &p, &report, &result));
        CHECK(result == LITRYN_OK && !p.table_repeats.length && !p.table_bands.length);
        litryn_text_display_view v;
        CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &v) == LITRYN_OK);
        bool same = v.line_count == cases[k].lines;
        for (size_t i = 0; same && i < v.line_count; ++i)
            same = litryn_text_display_line_placed(&v, i)->block_start == cases[k].tops[i] * in / 4;
        for (size_t i = 0; !same && i < v.line_count; ++i)
            fprintf(stderr, "repeated rows' limits, case %zu: line %zu top %g\n", k, i,
                    4.0 * (double)litryn_text_display_line_placed(&v, i)->block_start / (double)in);
        CHECK(same);
        const size_t where = (size_t)(strstr(cases[k].source, cases[k].at) - cases[k].source);
        const litryn_publishing_problem *problem = p.stand_ins.data;
        CHECK(p.stand_ins.length == 1 && problem->hint == cases[k].hint &&
              problem->origin.start <= where &&
              where < problem->origin.start + problem->origin.length);
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    const litryn_layout_unit two = (2 * in + 36) / 72;
    {
        static const char moved[] =
            LIMITS_HEAD "\\story(s,through:[a,b]){One.\n\nTwo.\n\nThree.\n\n"
                        "\\table(stroke:none,cell-inset:(top:2pt,right:0pt,bottom:0pt,left:0pt)){"
                        "\\row{A | B}\n\\row{C | D}}}\n";
        fixture f;
        litryn_vector svg;
        litryn_native_publication *publication = NULL;
        litryn_publishing *graph = NULL;
        CHECK(edges_page_svg(fonts, moved, &svg, &publication, &graph, &f));
        const litryn_native_presentation *child = NULL;
        CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication), 0, &child) ==
                  LITRYN_OK &&
              child);
        litryn_text_display_view v;
        CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) == LITRYN_OK &&
              v.line_count == 7);
        if (litryn_text_display_line_placed(&v, 3)->block_start != 6 * in / 4 + two)
            fprintf(stderr, "a row on from its inset: %lld\n",
                    (long long)litryn_text_display_line_placed(&v, 3)->block_start);
        CHECK(litryn_text_display_line_placed(&v, 3)->block_start == 6 * in / 4 + two &&
              litryn_text_display_line_placed(&v, 4)->block_start == 6 * in / 4 + two &&
              litryn_text_display_line_placed(&v, 5)->block_start == 7 * in / 4 + 2 * two);
        litryn_vector_destroy(&svg);
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph);
        destroy(&f);
    }
#undef LIMITS_HEAD
    puts("PASS repeated rows: a header row taller than its column over its foot, a part of a table "
         "without the header and footer rows that leave no room; a row on from its inset");
    return true;
}

/* Header and footer rows repeated after every break (LANGUAGE §8): with a footer row held back,
 * frame a holds the header and two body rows, b and c on the next page two and one, each part
 * after a break below the header's line repeated at its top and each part before one above the
 * footer's line repeated below its last row. Their lines are painted again there (the records
 * the scene orders among the lines: which line, its page and offset), as paint only, and each
 * part's table fill covers them; the PDF is deterministic and its repeated text untagged. */
static bool native_table_repeated(litryn_font_opentype *fonts, const char *proof_path)
{
    static const char source[] =
        "\\let(sand:(r:222,g:203,b:164))\n"
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt,align:start)\n"
        "\\document(style:basic)\n"
        "\\style(plain,font-weight:400,stroke:none)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:1in,inset:0in)\n"
        "  \\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0in)\n"
        "}\n"
        "\\page(q,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(c,x:0.5in,y:0.25in,width:3in,height:1.5in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a,b,c]){\\table(keep-together:false,stroke:none,cell-inset:0in,fill:"
        "sand,header-rows:1,"
        "header-style:plain,"
        "footer-rows:1){\\row{Head | Note}\n\\row{A | 1}\n\\row{B | 2}\n\\row{C | 3}\n"
        "\\row{D | 4}\n\\row{E | 5}\n\\row{Foot | End}}}\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    const litryn_native_presentation *child = NULL;
    CHECK(litryn_native_scene_child(scene, 0, &child) == LITRYN_OK && child);
    litryn_text_display_view v;
    CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) == LITRYN_OK);
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH, q = in / 4;
    /* Head, Note, A, 1, B, 2 in a; C, 3, D, 4 in b below a line left for Head; E, 5, Foot, End
     * in c, likewise. */
    static const long long tops[14] = {1, 1, 2, 2, 3, 3, 7, 7, 8, 8, 2, 2, 3, 3};
    CHECK(v.line_count == 14);
    for (size_t i = 0; i < 14; ++i)
    {
        if (litryn_text_display_line_placed(&v, i)->block_start != tops[i] * q)
            fprintf(stderr, "repeated rows line %zu at %lld\n", i,
                    (long long)(litryn_text_display_line_placed(&v, i)->block_start / (q / 4)));
        CHECK(litryn_text_display_line_placed(&v, i)->block_start == tops[i] * q &&
              litryn_text_display_line_page(&v, i) == (i < 10 ? 0u : 1u));
    }

    /* Head and Note before C (line 6) and before E (line 10); Foot and End after 2 (line 5) and
     * after 4 (line 9). */
    static const struct
    {
        size_t line, anchor, page;
        long long offset; /* In quarters of an inch. */
        bool after;
    } want[8] = {{12, 5, 0, 1, true},  {13, 5, 0, 1, true}, {0, 6, 0, 5, false},
                 {1, 6, 0, 5, false},  {12, 9, 0, 6, true}, {13, 9, 0, 6, true},
                 {0, 10, 1, 0, false}, {1, 10, 1, 0, false}};

    const litryn_native_table_repeat *r = child->table_repeats.data;
    CHECK(child->table_repeats.length == 8);
    size_t glyphs = 0, repeated = 0;
    for (size_t i = 0; i < 10; ++i)
    {
        glyphs += litryn_text_display_line_at(&v, i)
                      .glyph_count; /* The first page's: the SVG is that page's. */
    }
    for (size_t k = 0; k < 8; ++k)
    {
        bool found = false;
        for (size_t j = 0; j < 8 && !found; ++j)
        {
            found = r[j].line == want[k].line && r[j].anchor == want[k].anchor &&
                    r[j].page.own == want[k].page && r[j].block_offset == want[k].offset * q &&
                    r[j].inline_offset == 0 && r[j].after == want[k].after;
        }
        if (!found)
            fprintf(stderr, "repeated rows: no record %zu\n", k);
        CHECK(found);
        repeated += want[k].page ? 0 : litryn_text_display_line_at(&v, want[k].line).glyph_count;
    }
    /* Each repetition stands in a band of its column the inspection finds read-only, generated
     * paint with no edit target: frame b's header band from b's top, a line high. */
    litryn_inspection_view iv;
    litryn_inspection_work iw;
    CHECK(child->inspection &&
          litryn_native_inspection_get(child->inspection, &iv, &iw) == LITRYN_OK);
    size_t bands = 0;
    litryn_inspection_region band = {0};
    for (size_t i = 0; i < iv.region_count; ++i)
    {
        litryn_inspection_region region;
        CHECK(litryn_native_inspection_region(child->inspection, i, &region) == LITRYN_OK);
        if (region.edit_state == LITRYN_INSPECTION_EDIT_REPEATED)
        {
            CHECK(region.kind == LITRYN_INSPECTION_BLANK && !region.edit_target);
            band = region.line == 6 ? region : band;
            ++bands;
        }
    }
    CHECK(bands == 4 && band.page == 0 && band.top == 6 * q && band.bottom == 7 * q);
    size_t ids[8];
    size_t scratch[64];
    litryn_inspection_hit hit;
    CHECK(litryn_native_inspection_hit(child->inspection, iv.identity, 0, band.left + q,
                                       band.top + q / 2, (litryn_inspection_scratch){scratch, 64},
                                       ids, 8, &hit) == LITRYN_OK &&
          hit.region_count && hit.edit_state == LITRYN_INSPECTION_EDIT_REPEATED);
    /* Every glyph of the first page once, and the lines repeated there once more. */
    if (scene_occurrences(&svg, "<use ") != glyphs + repeated)
        fprintf(stderr, "repeated rows: %zu glyphs drawn, %zu + %zu\n",
                scene_occurrences(&svg, "<use "), glyphs, repeated);
    CHECK(scene_occurrences(&svg, "<use ") == glyphs + repeated);
    /* Frame b's part filled from b's top, where the header row is repeated. */
    CHECK(scene_occurrences(&svg, "\" d=\"M 0.500000000 1.500000000 L 3.500000000 1.500000000 ") ==
          1);
    /* Every glyph the page draws, repeated ones included, has its outline defined there (the
     * bytes end with a NUL for the search, which reads to it). */
    CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
    for (const char *at = strstr((const char *)svg.data, "href=\"#"); at;
         at = strstr(at + 1, "href=\"#"))
    {
        char id[64];
        const char *from = at + 7, *end = strchr(from, '"');
        CHECK(end && (size_t)(end - from) < sizeof(id) - 8);
        snprintf(id, sizeof(id), "id=\"%.*s\"", (int)(end - from), from);
        if (!scene_occurrences(&svg, id))
            fprintf(stderr, "repeated rows: no definition %s\n", id);
        CHECK(scene_occurrences(&svg, id) == 1);
    }
    litryn_vector_destroy(&svg);
    CHECK(scene_pdf_checks(scene, proof_path, "repeated-rows", 2, 0, 0));
    /* Its repeated lines are untagged pagination artifacts, each its own sequence; the lines
     * written are tagged. */
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    if (scene_occurrences(&pdf, "/Artifact << /Type /Pagination >> BDC") != 8)
        fprintf(stderr, "repeated rows: %zu artifacts\n",
                scene_occurrences(&pdf, "/Artifact << /Type /Pagination >> BDC"));
    CHECK(scene_occurrences(&pdf, "/Artifact << /Type /Pagination >> BDC") == 8);
    litryn_vector_destroy(&pdf);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    puts("PASS header and footer rows repeated after every break: their lines painted again at "
         "each part's top and foot, inside its fill, in SVG and PDF");
    return true;
}

/* Repeated rows with the default cell insets, a header row of a least height and a bottom-aligned
 * header cell, in two-column frames on two pages, with and without a baseline grid (whose rule
 * leaves a table's rows, written or repeated, at their leading), in the band of columns below a
 * spanning paragraph, and in frames that balance their columns (holding a table, they do not): each
 * repeated header stands at its part's column's top, and the part's first body row stands below it
 * exactly as the first body row stands below the header written; each repeated footer stands right
 * below its part's last row. */
static bool native_table_repeat_columns(litryn_font_opentype *fonts)
{
    /* Plain, with a baseline grid, below a spanning paragraph (a band of columns under a span
     * band) and in balanced frames. */
    for (unsigned variant = 0; variant < 4; ++variant)
    {
        const bool grid = variant == 1;
        const char *balance = variant == 3 ? ",column-balance:true" : "";
        char source[4096];
        int at =
            snprintf(source, sizeof(source),
                     "\\style(basic,font-family:\"Tinos\",font-size:10pt,leading:13pt,"
                     "space-before:0pt,space-after:0pt,align:start%s)\n"
                     "\\style(plain,font-weight:400,stroke:none)\n\\style(wide,span:all)\n"
                     "\\document(style:basic%s)\n"
                     "\\page(p,width:4in,height:3in,bleed:0in){\\frame(a,x:0.25in,y:0.25in,"
                     "width:3.5in,height:2.5in,inset:0in,columns:2,gutter:0.25in%s)}\n"
                     "\\page(q,width:4in,height:3in,bleed:0in){\\frame(b,x:0.25in,y:0.25in,"
                     "width:3.5in,height:2.5in,inset:0in,columns:2,gutter:0.25in%s)}\n"
                     "\\story(s,through:[a,b]){%s\n\n\\table(keep-together:false,header-rows:1,"
                     "header-style:plain,"
                     "footer-rows:1,stroke:(top:none,bottom:none,left:black)){"
                     "\\row(min-height:0.4in){Head | \\cell(vertical-align:bottom){Low}}\n",
                     grid ? ",baseline-grid-align:true" : "", grid ? ",baseline-grid:18pt" : "",
                     balance, balance, variant == 2 ? "\\block(wide){Before.}" : "Before.");
        for (int k = 0; k < 24; ++k)
        {
            at += snprintf(source + at, sizeof(source) - (size_t)at, "\\row{Row %d | %d}\n", k, k);
        }
        snprintf(source + at, sizeof(source) - (size_t)at, "\\row{Foot | End}}\n\nAfter.}\n");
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
              v.framed);
        /* Lines: Before, Head, Low, Row 0, 0, ...: the header's first line is 1, the first body
         * row's 3, the footer's first the last but two. */
        if (v.line_count != 1 + 2 + 48 + 2 + 1)
            fprintf(stderr, "repeated rows in columns, variant %u: %zu lines on %zu pages\n",
                    variant, v.line_count, v.page_count);
        CHECK(v.line_count == 1 + 2 + 48 + 2 + 1);
        const size_t head = 1, body = 3, foot = v.line_count - 3;
        const litryn_layout_unit below = litryn_text_display_line_placed(&v, body)->block_start -
                                         litryn_text_display_line_placed(&v, head)->block_start;
        const litryn_native_table_repeat *r = child->table_repeats.data;
        size_t heads = 0, feet = 0, pages = 0;
        for (size_t k = 0; k < child->table_repeats.length; ++k)
        {
            const litryn_line_box column = litryn_text_display_line_box(&v, r[k].anchor);
            pages = r[k].page.own > pages ? r[k].page.own : pages;
            CHECK(r[k].page.own == litryn_text_display_line_page(&v, r[k].anchor) &&
                  r[k].inline_offset ==
                      column.left - litryn_text_display_line_box(&v, r[k].line).left);
            if (r[k].line == head)
            {
                /* At its column's top less the header's inset, the body row below as written. */
                const litryn_layout_unit copy =
                    litryn_text_display_line_placed(&v, head)->block_start + r[k].block_offset;
                if (litryn_text_display_line_placed(&v, r[k].anchor)->block_start - copy != below ||
                    copy < column.top)
                    fprintf(
                        stderr, "repeated header at %lld, anchor %lld, column %lld\n",
                        (long long)copy,
                        (long long)litryn_text_display_line_placed(&v, r[k].anchor)->block_start,
                        (long long)column.top);
                CHECK(!r[k].after &&
                      litryn_text_display_line_placed(&v, r[k].anchor)->block_start - copy ==
                          below &&
                      copy >= column.top &&
                      copy - column.top ==
                          litryn_text_display_line_placed(&v, head)->block_start -
                              litryn_text_display_line_placed(&v, head - 1)->block_end);
                ++heads;
            }
            if (r[k].line == foot)
            {
                /* Right below its part's last row: as far below the anchor's line as the footer
                 * written is below the row before it. */
                const litryn_layout_unit copy =
                    litryn_text_display_line_placed(&v, foot)->block_start + r[k].block_offset;
                CHECK(r[k].after &&
                      copy > litryn_text_display_line_placed(&v, r[k].anchor)->block_end &&
                      copy - litryn_text_display_line_placed(&v, r[k].anchor)->block_end ==
                          litryn_text_display_line_placed(&v, foot)->block_start -
                              litryn_text_display_line_placed(&v, foot - 1)->block_end);
                ++feet;
            }
        }
        if (!heads || heads != feet || pages != 1)
            fprintf(stderr,
                    "repeated rows in columns, variant %u: %zu headers, %zu footers, last page "
                    "%zu\n",
                    variant, heads, feet, pages);
        CHECK(heads && heads == feet && pages == 1);
        if (grid)
        {
            /* With a baseline grid the rows keep their leading and the paragraph after the table
             * stands on the grid: its baseline a whole number of 18pt steps below its column's top,
             * within the grid's tolerance. */
            const size_t after = v.line_count - 1;
            const litryn_layout_unit step = (18 * LITRYN_LAYOUT_ONE_INCH + 36) / 72;
            const litryn_layout_unit down = litryn_text_display_line_placed(&v, after)->baseline -
                                            litryn_text_display_line_box(&v, after).top;
            const litryn_layout_unit off = down % step;
            if (off > (litryn_layout_unit)1 << 16 && step - off > (litryn_layout_unit)1 << 16)
                fprintf(stderr, "after the table, off the grid by %lld\n", (long long)off);
            CHECK(off <= (litryn_layout_unit)1 << 16 || step - off <= (litryn_layout_unit)1 << 16);
        }
        litryn_vector_destroy(&svg);
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph);
        destroy(&f);
    }
    puts("PASS repeated rows in two-column frames with insets, a least height and a bottom "
         "cell, on a baseline grid, below a span and in balanced frames: each header at its "
         "column's top, each body row below it and each footer below its part as written");
    return true;
}

/* `alternate-fill` (LANGUAGE §8): the second, fourth and sixth body rows take it, counted from
 * the first body row across the break into frame b, the repeated header row not counted and not
 * filled; a row's own fill is painted over it. Lines are 18pt (0.25in): frame a holds the header
 * and three body rows from 0.25in, frame b the repeated header and three more from 1.5in. */
static bool native_table_alternate(litryn_font_opentype *fonts)
{
    static const char source[] =
        "\\let(sand:(r:222,g:203,b:164))\n"
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt,align:start)\n"
        "\\document(style:basic)\n"
        "\\style(plain,font-weight:400,stroke:none)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:1in,inset:0in)\n"
        "  \\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a,b]){\\table(keep-together:false,stroke:none,cell-inset:0in,alternate-"
        "fill:sand,header-"
        "rows:1,header-style:plain){"
        "\\row{Head | h}\n\\row{A | 0}\n\\row{B | 1}\n\\row{C | 2}\n"
        "\\row(fill:black){D | 3}\n\\row{E | 4}\n\\row{F | 5}}}\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    /* B (0.75in), D (1.75in, under its own black fill) and F (2.25in). */
    static const char *const rows[3] = {
        "\" d=\"M 0.500000000 0.750000000 L 3.500000000 0.750000000 L 3.500000000 1.000000000 "
        "L 0.500000000 1.000000000 Z\" fill=\"#decba4\"",
        "\" d=\"M 0.500000000 1.750000000 L 3.500000000 1.750000000 L 3.500000000 2.000000000 "
        "L 0.500000000 2.000000000 Z\" fill=\"#decba4\"",
        "\" d=\"M 0.500000000 2.250000000 L 3.500000000 2.250000000 L 3.500000000 2.500000000 "
        "L 0.500000000 2.500000000 Z\" fill=\"#decba4\""};
    for (size_t k = 0; k < 3; ++k)
    {
        if (scene_occurrences(&svg, rows[k]) != 1)
            fprintf(stderr, "alternate fill %zu missing:\n%.*s\n", k, (int)svg.length,
                    (const char *)svg.data);
        CHECK(scene_occurrences(&svg, rows[k]) == 1);
    }
    CHECK(scene_occurrences(&svg, "fill=\"#decba4\"") == 3);
    const char *sand = strstr((const char *)svg.data, rows[1]);
    const char *black =
        strstr((const char *)svg.data,
               "\" d=\"M 0.500000000 1.750000000 L 3.500000000 1.750000000 L 3.500000000 "
               "2.000000000 L 0.500000000 2.000000000 Z\" fill=\"#000000\"");
    CHECK(sand && black && sand < black);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    puts("PASS alternate fills: every other body row counted across a break, header rows apart, "
         "under a row's own fill");
    return true;
}

/* `row-span` (LANGUAGE §8), every place from the source: 18pt lines, no inset, two columns of
 * 1.5in from 0.5in. The first row's first cell spans two rows and holds three lines; the second row
 * has its one cell in the second column, from the first row's foot; the second row ends at the
 * spanning cell's foot, so the third row starts there. The spanning cell's fill covers both rows;
 * the row rule under the first row stops at it. In frames a (four lines) and b, two paragraphs
 * before the table leave a line too few for the two rows spanned, which move together. A list's
 * markers in it stand on their items' lines and take no room, as in any cell. */
static bool native_table_row_span(litryn_font_opentype *fonts)
{
#define ROW_SPAN_HEAD \
    "\\let(sand:(r:222,g:203,b:164))\n" \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\page(p,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:1in,inset:0in)\n" \
    "  \\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0in)\n" \
    "}\n"
#define ROW_SPAN_TABLE \
    "\\table(stroke:none,cell-inset:0in,row-rule:black){" \
    "\\row{\\cell(row-span:2,fill:sand){A\\newline()B\\newline()C} | x}\n\\row{y}\n" \
    "\\row{p | q}}"

    static const struct
    {
        const char *source;
        size_t skip, count;
        /* Quarters of an inch, from the table's first line; -1 for a marker's left. */
        long long tops[11], lefts[11];
        /* The lines of its header rows in frame b again, how far below, and the fills painted. */
        size_t again;
        long long down;
        const char *fills[2];
    } cases[] = {
        /* A, B, C, x, y, p, q. */
        {ROW_SPAN_HEAD "\\story(s,through:[a,b]){" ROW_SPAN_TABLE "}\n",
         0,
         7,
         {1, 2, 3, 1, 2, 4, 4},
         .lefts = {2, 2, 2, 8, 8, 2, 8}},
        {ROW_SPAN_HEAD "\\story(s,through:[a,b]){One.\n\nTwo.\n\n" ROW_SPAN_TABLE "}\n",
         2,
         7,
         {6, 7, 8, 6, 7, 9, 9},
         .lefts = {2, 2, 2, 8, 8, 2, 8}},
        /* Centred in the two rows it spans, the first two lines deep: A, x, x, y, p, q. */
        {ROW_SPAN_HEAD
         "\\story(s,through:[a,b]){\\table(keep-together:false,stroke:none,cell-inset:0in){"
         "\\row{\\cell(row-span:2,vertical-align:center){A} | x\\newline()x}\n"
         "\\row{y}\n\\row{p | q}}}\n",
         0,
         6,
         {2, 1, 2, 3, 4, 4},
         .lefts = {2, 8, 8, 8, 2, 8}},
        /* Two header rows, a cell spanning both, then four body rows: H, h, g, then r and its
         * number four times; frame b holds the last two below the header rows repeated, with H's
         * fill over both, as in frame a. */
        {ROW_SPAN_HEAD "\\story(s,through:[a,b]){\\table(keep-together:false,stroke:none,cell-"
                       "inset:0in,header-rows:2){"
                       "\\row{\\cell(row-span:2,fill:sand){H} | h}\n\\row{g}\n"
                       "\\row{r | 0}\n\\row{r | 1}\n\\row{r | 2}\n\\row{r | 3}}}\n",
         0,
         11,
         {1, 1, 2, 3, 3, 4, 4, 8, 8, 9, 9},
         {2, 8, 8, 2, 8, 2, 8, 2, 8, 2, 8},
         3,
         5,
         {"\" d=\"M 0.500000000 0.250000000 L 2.000000000 0.250000000 L 2.000000000 "
          "0.750000000 L 0.500000000 0.750000000 Z\" fill=\"#decba4\"",
          "\" d=\"M 0.500000000 1.500000000 L 2.000000000 1.500000000 L 2.000000000 "
          "2.000000000 L 0.500000000 2.000000000 Z\" fill=\"#decba4\""}},
        /* After three paragraphs the first row, a one-line span beside x, would fit frame a's
         * last line and the second row would not: they move to frame b together. A, x, y, p, q. */
        {ROW_SPAN_HEAD "\\story(s,through:[a,b]){One.\n\nTwo.\n\nThree.\n\n"
                       "\\table(keep-together:false,stroke:none,cell-inset:0in){\\row{\\cell(row-"
                       "span:2){A} | x}\n\\row{y}\n"
                       "\\row{p | q}}}\n",
         3,
         5,
         {6, 6, 7, 8, 8},
         .lefts = {2, 8, 8, 2, 8}},
        /* A list of two items over the two rows: each marker and its item, x, y, p, q. */
        {ROW_SPAN_HEAD
         "\\story(s,through:[a,b]){\\table(keep-together:false,stroke:none,cell-inset:0in){"
         "\\row{\\cell(row-span:2){\\list(start-indent:0.25in){\\item{A}\\item{B}}} | x}\n"
         "\\row{y}\n\\row{p | q}}}\n",
         0,
         8,
         {1, 1, 2, 2, 1, 2, 3, 3},
         .lefts = {-1, 3, -1, 3, 8, 8, 2, 8}},
        /* The row spanned into has a cell too many and stands as its bytes: the cell ends above
         * it. A, B, C, x, the row, p, q. */
        {ROW_SPAN_HEAD
         "\\story(s,through:[a,b]){\\table(keep-together:false,stroke:none,cell-inset:0in){"
         "\\row{\\cell(row-span:2){A\\newline()B\\newline()C} | x}\n"
         "\\row{y | z}\n\\row{p | q}}}\n",
         0,
         7,
         {1, 2, 3, 1, 4, 6, 6},
         .lefts = {2, 2, 2, 8, 2, 2, 8}},
        /* The row that cell stands in is as deep as it, in frame b below the header row repeated,
         * and x centred in it; no room is left for the row that is a problem. H, h, r, 0, r, 1, x,
         * A, B, C. */
        {ROW_SPAN_HEAD "\\story(s,through:[a,b]){One.\n\n"
                       "\\table(stroke:none,cell-inset:0in,header-rows:1){\\row{H | h}\n"
                       "\\row{r | 0}\n\\row{r | 1}\n\\row{\\cell(vertical-align:center){x} | "
                       "\\cell(row-span:2,fill:sand){A\\newline()B\\newline()C}}\n"
                       "\\row{y | z}}}\n",
         1,
         10,
         {2, 2, 3, 3, 4, 4, 8, 7, 8, 9},
         {2, 8, 2, 8, 2, 8, 2, 8, 8, 8},
         2,
         4,
         {"\" d=\"M 2.000000000 1.750000000 L 3.500000000 1.750000000 L 3.500000000 "
          "2.500000000 L 2.000000000 2.500000000 Z\" fill=\"#decba4\""}},
        /* Such a row keeps with neither row beside it: only the first has room in frame a. a, b,
         * the row, d, e. */
        {ROW_SPAN_HEAD
         "\\story(s,through:[a,b]){One.\n\nTwo.\n\nThree.\n\n"
         "\\table(keep-together:false,stroke:none,cell-inset:0in){\\row{a | b}\n\\row{c}\n"
         "\\row{d | e}}}\n",
         3,
         5,
         {4, 4, 6, 7, 7},
         .lefts = {2, 8, 2, 2, 8}},
    };

#undef ROW_SPAN_HEAD
#undef ROW_SPAN_TABLE
    const litryn_layout_unit q = LITRYN_LAYOUT_ONE_INCH / 4;
    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); ++k)
    {
        fixture f;
        litryn_vector svg;
        litryn_native_publication *publication = NULL;
        litryn_publishing *graph = NULL;
        CHECK(edges_page_svg(fonts, cases[k].source, &svg, &publication, &graph, &f));
        const litryn_native_presentation *child = NULL;
        CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication), 0, &child) ==
                  LITRYN_OK &&
              child);
        litryn_text_display_view v;
        CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) == LITRYN_OK);
        const size_t skip = cases[k].skip;
        bool same = v.line_count == cases[k].count + skip;
        for (size_t i = 0; same && i < cases[k].count; ++i)
        {
            same = litryn_text_display_line_placed(&v, skip + i)->block_start ==
                       cases[k].tops[i] * q &&
                   (cases[k].lefts[i] < 0 ||
                    litryn_text_display_line_placed(&v, skip + i)->inline_origin ==
                        cases[k].lefts[i] * q);
        }
        const litryn_native_table_repeat *r = child->table_repeats.data;
        size_t repeated = 0;
        for (size_t j = 0; j < child->table_repeats.length; ++j)
        {
            repeated += !r[j].after && r[j].line < skip + cases[k].again &&
                        r[j].block_offset == cases[k].down * q;
        }
        if (repeated != cases[k].again || child->table_repeats.length != repeated)
        {
            fprintf(stderr, "row span repeats: %zu of %zu\n", repeated,
                    child->table_repeats.length);
            same = false;
        }
        for (size_t j = 0; j < 2 && cases[k].fills[j]; ++j)
        {
            if (scene_occurrences(&svg, cases[k].fills[j]) != 1)
            {
                fprintf(stderr, "row span fill %zu:\n%.*s\n", j, (int)svg.length,
                        (const char *)svg.data);
                same = false;
            }
        }
        if (!same)
        {
            fprintf(stderr, "row span case %zu: %zu lines\n", k, v.line_count);
            for (size_t i = 0; i < v.line_count; ++i)
                fprintf(stderr, "  line %zu top %lld left %lld\n", i,
                        (long long)(litryn_text_display_line_placed(&v, i)->block_start * 4 /
                                    LITRYN_LAYOUT_ONE_INCH),
                        (long long)(litryn_text_display_line_placed(&v, i)->inline_origin * 4 /
                                    LITRYN_LAYOUT_ONE_INCH));
        }
        CHECK(same);
        if (!k)
        {
            /* The spanning cell's fill: column one, from the first row's top to the second's
             * foot. The rule under the first row, in the second column only. */
            static const char fill[] =
                "\" d=\"M 0.500000000 0.250000000 L 2.000000000 0.250000000 L 2.000000000 "
                "1.000000000 L 0.500000000 1.000000000 Z\" fill=\"#decba4\"";
            if (scene_occurrences(&svg, fill) != 1)
                fprintf(stderr, "row span fill:\n%.*s\n", (int)svg.length, (const char *)svg.data);
            CHECK(scene_occurrences(&svg, fill) == 1);
            CHECK(scene_occurrences(
                      &svg, "d=\"M 3.500000000 0.500000000 L 2.000000000 0.500000000\"") == 1 &&
                  !scene_occurrences(&svg,
                                     "d=\"M 3.500000000 0.500000000 L 0.500000000 0.500000000\"") &&
                  scene_occurrences(
                      &svg, "d=\"M 3.500000000 1.000000000 L 0.500000000 1.000000000\"") == 1);
        }
        litryn_vector_destroy(&svg);
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph);
        destroy(&f);
    }
    puts("PASS row spans: a cell over two rows, the row beside it from the first's foot, the next "
         "below it, its fill over both rows and no rule across it; the rows spanned move together, "
         "and a row that is a problem stands below the cells spanning into it, by itself, the row "
         "they stand in as deep as they are");
    return true;
}

/* `span` on a table (LANGUAGE §8): in two-column frames 3.5in wide, a table spanning all their
 * columns resolves against the span's measure, its cells set in span bands across the frame; it
 * breaks into the next frame still spanning, its header row repeated there; the paragraph after it
 * goes back to a column. */
static bool native_table_spanning(litryn_font_opentype *fonts)
{
    char source[4096];
    int at = snprintf(source, sizeof(source),
                      "\\style(basic,font-family:\"Tinos\",font-size:10pt,leading:13pt,"
                      "space-before:0pt,space-after:0pt,align:start)\n"
                      "\\document(style:basic)\n"
                      "\\style(plain,font-weight:400,stroke:none)\n"
                      "\\page(p,width:4in,height:3in,bleed:0in){\\frame(a,x:0.25in,y:0.25in,"
                      "width:3.5in,height:2.5in,inset:0in,columns:2,gutter:0.25in)}\n"
                      "\\page(q,width:4in,height:3in,bleed:0in){\\frame(b,x:0.25in,y:0.25in,"
                      "width:3.5in,height:2.5in,inset:0in,columns:2,gutter:0.25in)}\n"
                      "\\story(s,through:[a,b]){Before.\n\n"
                      "\\table(keep-together:false,span:all,header-rows:1,header-style:plain,"
                      "stroke:(top:none,bottom:"
                      "none,left:black)){"
                      "\\row{Head | Note}\n");
    for (int k = 0; k < 16; ++k)
    {
        at += snprintf(source + at, sizeof(source) - (size_t)at, "\\row{Row %d | %d}\n", k, k);
    }
    snprintf(source + at, sizeof(source) - (size_t)at, "}\n\nAfter.}\n");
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
          v.framed);
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH;
    if (v.line_count != 1 + 34 + 1)
        fprintf(stderr, "spanning table: %zu lines\n", v.line_count);
    CHECK(v.line_count == 1 + 34 + 1);
    /* Before and After in a column; every cell in a band across the frame. */
    const litryn_layout_unit column =
        litryn_text_display_line_box(&v, 0).right - litryn_text_display_line_box(&v, 0).left;
    CHECK(column < 2 * in && litryn_text_display_line_box(&v, v.line_count - 1).right -
                                     litryn_text_display_line_box(&v, v.line_count - 1).left ==
                                 column);
    size_t pages = 0;
    for (size_t i = 1; i + 1 < v.line_count; ++i)
    {
        if (litryn_text_display_line_box(&v, i).right - litryn_text_display_line_box(&v, i).left !=
                7 * in / 2 ||
            litryn_text_display_line_box(&v, i).left != in / 4)
            fprintf(stderr, "spanning table line %zu box %lld..%lld\n", i,
                    (long long)litryn_text_display_line_box(&v, i).left,
                    (long long)litryn_text_display_line_box(&v, i).right);
        CHECK(litryn_text_display_line_box(&v, i).right -
                      litryn_text_display_line_box(&v, i).left ==
                  7 * in / 2 &&
              litryn_text_display_line_box(&v, i).left == in / 4);
        pages |= (size_t)1 << litryn_text_display_line_page(&v, i);
    }
    /* Two columns of 1.75in, half the span's measure: each row's second cell that far right of its
     * first. */
    for (size_t i = 1; i + 1 < v.line_count; i += 2)
    {
        CHECK(litryn_text_display_line_placed(&v, i + 1)->inline_origin -
                  litryn_text_display_line_placed(&v, i)->inline_origin ==
              7 * in / 4);
    }
    /* Broken onto the next page, the header row repeated there. */
    const litryn_native_table_repeat *r = child->table_repeats.data;
    size_t repeated = 0;
    for (size_t k = 0; k < child->table_repeats.length; ++k)
    {
        repeated += r[k].page.own == 1 && !r[k].after;
    }
    /* The last measure is the span of all the columns. */
    const litryn_layout_unit *spans = child->table_spans.data;
    CHECK(pages == 3 && repeated == 2 && child->table_spans.length &&
          spans[child->table_spans.length - 1] == 7 * in / 2);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    puts("PASS a table spanning its frames' columns: resolved at the span's measure, broken onto "
         "the next page still spanning, its header row repeated there");
    return true;
}

/* The space beside a table's drawn edges (LANGUAGE "Built-in looks"), every line's top in points
 * from the source's numbers: 18pt lines in a frame from 18pt down, a table's cells with no inset.
 * Text stands 6pt off an edge that draws, or the space in force where that is more; a caption there
 * keeps its own spaces; an edge that draws nothing, and a table at its frame's top, add none. */
static bool native_table_spaces(litryn_font_opentype *fonts)
{
    static const struct
    {
        const char *name, *after, *text;
        size_t count;
        int tops[8];
    } cases[] = {
        {"built-in lines",
         "0pt",
         "Before.\n\n\\table(cell-inset:0in){\\row{A | B}}\n\nAfter.",
         4,
         {18, 42, 42, 66}},
        {"more space in force",
         "10pt",
         "Before.\n\n\\table(cell-inset:0in){\\row{A | B}}\n\nAfter.",
         4,
         {18, 46, 46, 74}},
        {"less space in force",
         "4pt",
         "Before.\n\n\\table(cell-inset:0in){\\row{A | B}}\n\nAfter.",
         4,
         {18, 42, 42, 66}},
        {"the table's own space",
         "0pt",
         "Before.\n\n\\block(space-after:9pt){\\table(cell-inset:0in){\\row{A | B}}}\n\nAfter.",
         4,
         {18, 42, 42, 69}},
        {"nothing drawn",
         "0pt",
         "Before.\n\n\\table(cell-inset:0in,stroke:none){\\row{A | B}}\n\nAfter.",
         4,
         {18, 36, 36, 54}},
        {"rules between rows",
         "0pt",
         "Before.\n\n\\table(cell-inset:0in,stroke:none,row-rule:black,column-rule:black)"
         "{\\row{A | B}\\row{C | D}}\n\nAfter.",
         6,
         {18, 36, 36, 54, 54, 72}},
        {"a fill",
         "0pt",
         "Before.\n\n\\table(cell-inset:0in,stroke:none,fill:black){\\row{A | B}}\n\nAfter.",
         4,
         {18, 42, 42, 66}},
        {"a last row's cell",
         "0pt",
         "Before.\n\n\\table(cell-inset:0in,stroke:none){\\row{A | B}\\row{C | "
         "\\cell(fill:black){D}}}\n\nAfter.",
         6,
         {18, 36, 36, 54, 54, 78}},
        {"a cell reaching the last row",
         "0pt",
         "Before.\n\n\\table(cell-inset:0in,stroke:none){\\row{A | B}\\row{C | "
         "\\cell(row-span:2,stroke:(bottom:black)){D}}\\row{E}}\n\nAfter.",
         7,
         {18, 36, 36, 54, 54, 72, 96}},
        {"a header's fill",
         "0pt",
         "Before.\n\n\\table(cell-inset:0in,stroke:none,header-rows:1,"
         "header-style:head){\\row{A | B}\\row{C | D}}\n\nAfter.",
         6,
         {18, 42, 42, 60, 60, 78}},
        {"the frame's top",
         "0pt",
         "\\table(cell-inset:0in){\\row{A | B}}\n\nAfter.",
         3,
         {18, 18, 42}},
        {"two tables",
         "0pt",
         "\\table(cell-inset:0in){\\row{A | B}}\n\n\\table(cell-inset:0in){\\row{C | D}}\n\nAfter.",
         5,
         {18, 18, 42, 42, 66}},
        {"after a heading",
         "0pt",
         "\\heading(font-size:12pt){H}\n\n\\table(cell-inset:0in){\\row{A | B}}\n\nAfter.",
         4,
         {18, 42, 42, 66}},
        {"a caption above",
         "0pt",
         "Before.\n\n\\table(cell-inset:0in){\\caption{Cap.}\\row{A | B}}\n\nAfter.",
         5,
         {18, 42, 66, 66, 90}},
        {"a caption below",
         "0pt",
         "Before.\n\n\\table(cell-inset:0in){\\row{A | B}\\caption{Cap.}}\n\nAfter.",
         5,
         {18, 42, 42, 66, 96}},
        {"an item opening with a table",
         "0pt",
         "Before.\n\n\\list{\\item{\\table(cell-inset:0in){\\row{A | B}}}}\n\nAfter.",
         5,
         {18, 42, 42, 42, 66}},
    };

    bool good = true;
    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); ++k)
    {
        char source[2048];
        snprintf(source, sizeof(source),
                 "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,"
                 "space-before:0pt,space-after:%s,align:start)\n"
                 "\\document(style:basic)\n"
                 "\\style(head,fill:black,stroke:none)\n"
                 "\\page(p,width:4in,height:4in,bleed:0in){\\frame(a,x:0.5in,y:0.25in,width:3in,"
                 "height:3.5in,inset:0in)}\n"
                 "\\story(s,through:[a]){%s}\n",
                 cases[k].after, cases[k].text);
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
        CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) == LITRYN_OK);
        bool same = v.line_count == cases[k].count;
        for (size_t i = 0; same && i < v.line_count; ++i)
        {
            /* Each length above rounded once, to the nearest unit. */
            const litryn_layout_unit off = litryn_text_display_line_placed(&v, i)->block_start -
                                           cases[k].tops[i] * LITRYN_LAYOUT_ONE_INCH / 72;
            same = off >= -4 && off <= 4;
        }
        if (!same)
        {
            fprintf(stderr, "table space, %s:", cases[k].name);
            for (size_t i = 0; i < v.line_count; ++i)
                fprintf(stderr, " %g",
                        (double)litryn_text_display_line_placed(&v, i)->block_start * 72 /
                            (double)LITRYN_LAYOUT_ONE_INCH);
            fputc('\n', stderr);
            good = false;
        }
        litryn_vector_destroy(&svg);
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph);
        destroy(&f);
    }
    CHECK(good);
    puts(
        "PASS text stands 6pt off a table's drawn edges, or the space in force where that is more");
    return true;
}

/* A table's text placed by its insets, each line's left and top in points from the source's
 * numbers: 18pt lines, two 108pt columns. A side a record leaves out keeps what it stands over: the
 * built-in 2pt and 4pt under `cell-inset`, the table's under a cell's own `inset` or every cell's
 * style. */
static bool native_table_insets(litryn_font_opentype *fonts)
{
    static const struct
    {
        const char *style, *table;
        int left[3], top[3]; /* A, B and the line after the table. */
    } cases[] = {
        {"", "\\table(stroke:none){\\row{A | B}}", {4, 112, 0}, {2, 2, 22}},
        {"", "\\table(stroke:none,cell-inset:(top:6pt)){\\row{A | B}}", {4, 112, 0}, {6, 6, 26}},
        {"",
         "\\table(stroke:none){\\row{\\cell(inset:(left:10pt)){A} | B}}",
         {10, 112, 0},
         {2, 2, 22}},
        {"",
         "\\table(stroke:none,cell-inset:(top:6pt)){\\row{\\cell(inset:(left:10pt)){A} | B}}",
         {10, 112, 0},
         {6, 6, 26}},
        {"\\style(for:\\cell,inset:(left:10pt))\n",
         "\\table(stroke:none,cell-inset:(top:6pt)){\\row{A | B}}",
         {10, 118, 0},
         {6, 6, 26}},
    };

    bool good = true;
    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); ++k)
    {
        char source[1024];
        snprintf(source, sizeof(source),
                 "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,"
                 "space-before:0pt,space-after:0pt,align:start)\n"
                 "\\document(style:basic)\n%s"
                 "\\page(p,width:4in,height:4in,bleed:0in){\\frame(a,x:0.5in,y:0.25in,width:3in,"
                 "height:3.5in,inset:0in)}\n"
                 "\\story(s,through:[a]){%s\n\nAfter.}\n",
                 cases[k].style, cases[k].table);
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
              v.line_count == 3);
        for (size_t i = 0; i < 3; ++i)
        {
            const double point = (double)LITRYN_LAYOUT_ONE_INCH / 72;
            const double left = (double)(litryn_text_display_line_placed(&v, i)->inline_origin -
                                         litryn_text_display_line_placed(&v, 2)->inline_origin);
            const double top =
                (double)litryn_text_display_line_placed(&v, i)->block_start - 18 * point;
            if (fabs(left / point - cases[k].left[i]) > 0.001 ||
                fabs(top / point - cases[k].top[i]) > 0.001)
            {
                fprintf(stderr, "table inset %zu line %zu: %g %g\n", k, i, left / point,
                        top / point);
                good = false;
            }
        }
        litryn_vector_destroy(&svg);
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph);
        destroy(&f);
    }
    CHECK(good);
    puts("PASS a table's and a cell's insets keep each side their record leaves out");
    return true;
}

#endif
