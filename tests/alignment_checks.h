#ifndef LITRYN_ALIGNMENT_CHECKS_H
#define LITRYN_ALIGNMENT_CHECKS_H

/* Where text and what stands across a column align, read in PDF output. Included by
 * test_pdf_reading.h after what it reads the output with. */

/* `\\align(center){…}` is `\\block(align: center){…}`, written or made in Lua; `left` and `right`
 * are the start and the end of a line written from left to right, and the end and the start of one
 * written from right to left; and a style's `align` places a table, a figure and an equation as
 * their own option does, a named style's, its base's or a `for:` style's, leaving the text in the
 * table as it stands. */
static bool alignments_said(void)
{
#define SAID_TEXT(open) "\\paginate(a){Before.\n\n" open "{One line.\n\nAnd another.}\n\nAfter.}\n"
#define SAID_LUA(call) \
    "\\command(made, returns: blocks){ return " call \
    " }\n\\paginate(a){Before.\n\n\\made\n\nAfter.}\n"
#define SAID_LINES(options) "\\document(" options ")\n\\paginate(a){Some words.\n\nAnd others.}\n"
#define SAID_PLACES(head, own) \
    head "\\paginate(a){Before.\n\n\\figure(kind: plate" own \
         "){\\rectangle(width: 12pt, height: 12pt, fill: black)\\caption{Quay.}}\n\n" \
         "\\table(width: 2in" own "){\\row{a | b}\\caption{Port.}}\n\n" \
         "\\equation(e" own "){a+b}\n\nAfter.}\n"
#define SAID_FOR(at) \
    "\\style(for: \\figure(kind: plate), align: " at ")\n\\style(for: \\table, align: " at \
    ")\n\\style(for: \\equation, align: " at ")\n"
#define SAID_MADE(head, own) \
    head "\\command(made, returns: blocks){ return doc.content{" \
         "doc.figure{" own "body = {doc.rectangle{width = 6 * mm, height = 6 * mm, fill = " \
         "'black'}, doc.caption{body = 'Quay.'}}}, " \
         "doc.table{" own "width = 2 * inch, body = {doc.row{body = {'a', 'b'}}, " \
         "doc.caption{body = 'Port.'}}}} }\n\\paginate(a){Before.\n\n\\made\n\nAfter.}\n"

    static const document_pair pairs[] = {
        {"form", SAID_TEXT("\\align(end)"), SAID_TEXT("\\block(align: end)"), true},
        {"form-justified", SAID_TEXT("\\align(full-justify)"),
         SAID_TEXT("\\block(align: full-justify)"), true},
        {"form-named", SAID_TEXT("\\align(align: end)"), SAID_TEXT("\\block(align: end)"), true},
        {"form-other", SAID_TEXT("\\align(end)"), SAID_TEXT("\\block(align: center)"), false},
        {"lua", SAID_LUA("doc.align{align = 'end', body = 'Some words.'}"),
         SAID_LUA("doc.block{align = 'end', body = 'Some words.'}"), true},
        {"left", SAID_LINES("align: left"), SAID_LINES("align: start"), true},
        {"right", SAID_LINES("align: right"), SAID_LINES("align: end"), true},
        {"left-rtl", SAID_LINES("direction: rtl, align: left"),
         SAID_LINES("direction: rtl, align: end"), true},
        {"right-rtl", SAID_LINES("direction: rtl, align: right"),
         SAID_LINES("direction: rtl, align: start"), true},
        {"places-left", SAID_PLACES("", ", align: left"), SAID_PLACES("", ", align: start"), true},
        {"places-right", SAID_PLACES("", ", align: right"), SAID_PLACES("", ", align: end"), true},
        {"styles-for", SAID_PLACES(SAID_FOR("end"), ""), SAID_PLACES("", ", align: end"), true},
        {"styles-start", SAID_PLACES(SAID_FOR("start"), ""), SAID_PLACES("", ", align: start"),
         true},
        {"styles-centred", SAID_PLACES(SAID_FOR("center"), ""), SAID_PLACES("", ""), true},
        {"styles-spine", SAID_PLACES("\\document(binding: left)\n" SAID_FOR("outside"), ""),
         SAID_PLACES("\\document(binding: left)\n", ", align: outside"), true},
        {"styles-own-first", SAID_PLACES(SAID_FOR("end"), ", align: start"),
         SAID_PLACES("", ", align: start"), true},
        {"styles-named", SAID_PLACES("\\style(q, align: right)\n", ", style: q"),
         SAID_PLACES("", ", align: right"), true},
        {"styles-named-first",
         SAID_PLACES("\\style(q, align: start)\n" SAID_FOR("end"), ", style: q"),
         SAID_PLACES("", ", align: start"), true},
        {"styles-base", SAID_PLACES("\\style(p, align: end)\n\\style(q, base: p)\n", ", style: q"),
         SAID_PLACES("", ", align: end"), true},
        {"styles-text", SAID_PLACES("\\document(align: end)\n" SAID_FOR("start"), ""),
         SAID_PLACES("\\document(align: end)\n", ", align: start"), true},
        {"styles-made", SAID_MADE(SAID_FOR("end") "\\style(for: \\figure, align: end)\n", ""),
         SAID_MADE("", "align = 'end', "), true},
        {"styles-justified",
         "\\style(q, align: justify, font-size: 9pt)\n\\paginate(a){\\table(style: q){\\row{a | "
         "b}}}\n",
         "\\style(q, font-size: 9pt)\n\\paginate(a){\\table(style: q){\\row{a | b}}}\n", true},
        {"styles-rows", "\\style(q, align: end)\n\\paginate(a){\\table{\\row(style: q){a | b}}}\n",
         "\\paginate(a){\\table{\\row{\\cell(align: end){a} | \\cell(align: end){b}}}}\n", true},
    };

#undef SAID_TEXT
#undef SAID_LUA
#undef SAID_LINES
#undef SAID_PLACES
#undef SAID_FOR
#undef SAID_MADE
    CHECK(pairs_hold("said", pairs, sizeof(pairs) / sizeof(pairs[0])));
    puts("PASS \\align is a \\block's short form; left and right are those sides in either "
         "direction; "
         "a style's align places tables, figures and equations as their own does");
    return true;
}

/* A table's `column-align` sets each cell as its own `align` does, by the column it starts in: one
 * word alone every column, a list named or made in Lua as one written, over the text round the
 * table; the cell's own, its style's and its row's come first. */
static bool columns_aligned(void)
{
#define COLUMNS_OF(head, options, rows) \
    head "\\paginate(a){Before.\n\n\\table(width: 4in" options "){" rows \
         "\\caption{Port.}}\n\nAfter.}\n"
#define COLUMNS_MADE(options, rows) \
    "\\command(made, returns: blocks){ return doc.table{width = 4 * inch, " options \
    "body = {" rows "}} }\n" \
    "\\paginate(a){Before.\n\n\\made\n\nAfter.}\n"
#define COLUMNS_ROWS "\\row{a | b | c}\\row{d | \\cell{e\n\nand e} | \\cell{f}}"
#define COLUMNS_SET(one, two, three) \
    "\\row{\\cell(align: " one "){a} | \\cell(align: " two "){b} | \\cell(align: " three "){c}}" \
    "\\row{\\cell(align: " one "){d} | \\cell(align: " two "){e\n\nand e} | \\cell(align: " three \
    "){f}}"
    static const document_pair pairs[] = {
        {"list", COLUMNS_OF("", ", column-align: [start, center, end]", COLUMNS_ROWS),
         COLUMNS_OF("", "", COLUMNS_SET("start", "center", "end")), true},
        {"other", COLUMNS_OF("", ", column-align: [start, center, end]", COLUMNS_ROWS),
         COLUMNS_OF("", "", COLUMNS_ROWS), false},
        {"alone", COLUMNS_OF("", ", column-align: right", COLUMNS_ROWS),
         COLUMNS_OF("", "", COLUMNS_SET("end", "end", "end")), true},
        {"named",
         COLUMNS_OF("\\let(sides: [center, full-justify, end])\n", ", column-align: sides",
                    COLUMNS_ROWS),
         COLUMNS_OF("", "", COLUMNS_SET("center", "full-justify", "end")), true},
        {"widths",
         COLUMNS_OF("", ", column-align: [end, start, center], column-widths: [1in, 1fr, 25%]",
                    COLUMNS_ROWS),
         COLUMNS_OF("", ", column-widths: [1in, 1fr, 25%]", COLUMNS_SET("end", "start", "center")),
         true},
        {"width-alone", COLUMNS_OF("", ", column-widths: 1in", COLUMNS_ROWS),
         COLUMNS_OF("", ", column-widths: [1in, 1in, 1in]", COLUMNS_ROWS), true},
        {"round",
         COLUMNS_OF("\\document(align: end)\n", ", column-align: [start, center, end]",
                    COLUMNS_ROWS),
         COLUMNS_OF("\\document(align: end)\n", "", COLUMNS_SET("start", "center", "end")), true},
        {"own-first",
         COLUMNS_OF("\\style(q, align: center)\n", ", column-align: end",
                    "\\row{a | \\cell(align: start){b} | \\cell(style: q){c}}"),
         COLUMNS_OF("", "",
                    "\\row{\\cell(align: end){a} | \\cell(align: start){b} | "
                    "\\cell(align: center){c}}"),
         true},
        {"rows-first",
         COLUMNS_OF("\\style(q, align: center)\n",
                    ", column-align: end, header-rows: 1, header-style: q",
                    "\\row{a | b}\\row(style: q){c | \\cell{d}}\\row{e | f}"),
         COLUMNS_OF("\\style(q, align: center)\n", ", header-rows: 1, header-style: q",
                    "\\row{a | b}\\row(style: q){c | \\cell{d}}"
                    "\\row{\\cell(align: end){e} | \\cell(align: end){f}}"),
         true},
        {"cells-first",
         COLUMNS_OF("\\style(for: \\cell, align: center)\n", ", column-align: end",
                    "\\row{a | \\cell{b}}"),
         COLUMNS_OF("\\style(for: \\cell, align: center)\n", "", "\\row{a | \\cell{b}}"), true},
        {"cells-other",
         COLUMNS_OF("\\style(for: \\cell, font-size: 9pt)\n", ", column-align: end",
                    "\\row{a | \\cell{b}}"),
         COLUMNS_OF("\\style(for: \\cell, font-size: 9pt, align: end)\n", "",
                    "\\row{a | \\cell{b}}"),
         true},
        {"spans",
         COLUMNS_OF("", ", column-align: [start, center, end]",
                    "\\row{\\cell(row-span: 2){a} | \\cell(span: 2){b}}\\row{c | d}"),
         COLUMNS_OF("", "",
                    "\\row{\\cell(row-span: 2, align: start){a} | "
                    "\\cell(span: 2, align: center){b}}"
                    "\\row{\\cell(align: center){c} | \\cell(align: end){d}}"),
         true},
        {"made",
         COLUMNS_MADE("column_align = {'end', 'center'}, ",
                      "doc.row{body = {'a', 'b'}}, doc.row{body = {doc.cell{body = 'c'}, "
                      "doc.cell{body = doc.align{align = 'start', body = 'd'}}}}"),
         COLUMNS_MADE("", "doc.row{body = {doc.cell{body = doc.align{align = 'end', body = 'a'}}, "
                          "doc.cell{body = doc.align{align = 'center', body = 'b'}}}}, "
                          "doc.row{body = {doc.cell{body = doc.align{align = 'end', body = 'c'}}, "
                          "doc.cell{body = doc.align{align = 'start', body = 'd'}}}}"),
         true},
        {"made-alone",
         COLUMNS_MADE("column_align = 'end', column_widths = 1 * inch, ",
                      "doc.row{body = {'a', 'b'}}"),
         COLUMNS_MADE("column_align = {'end', 'end'}, column_widths = {1 * inch, 1 * inch}, ",
                      "doc.row{body = {'a', 'b'}}"),
         true},
    };
#undef COLUMNS_OF
#undef COLUMNS_MADE
#undef COLUMNS_ROWS
#undef COLUMNS_SET
    CHECK(pairs_hold("columns", pairs, sizeof(pairs) / sizeof(pairs[0])));
    puts("PASS column-align sets each column's cells as their own align does, under a cell's, its "
         "style's and its row's; one alone is every column's");
    return true;
}

/* The left edge, in inches, of the one picture `source` paints. */
static bool picture_at(const char *source, const char *name, double *x)
{
    bytes svg = {0};
    CHECK(output_of(source, name, ".svg", "--format svg", &svg));
    const unsigned char *painted = find_in(svg.data, svg.length, "<image ");
    CHECK(painted && sscanf((const char *)painted, "<image x=\"%lf\"", x) == 1);
    bytes_free(&svg);
    return true;
}

/* An `align` in a style that places nothing is told: a justified one named by a table, a figure
 * and an equation alone is a property no use applies (4047), one a paragraph names too is not; a
 * figure's style that says nothing else applies nothing there (3280, at its name); and a numbered
 * equation's that says the end, where its number stands, is refused at the style's value (3345). */
static bool unplaced_alignments_told(void)
{
    static const char unused[] =
        "\\style(wide, align: justify, numbering: none)\n"
        "\\style(both, align: justify, numbering: none)\n"
        "\\paginate(a){\\table(style: wide){\\row{a | b}}\n\n"
        "\\figure(style: wide){\\rectangle(width: 12pt, height: 12pt, fill: black)}\n\n"
        "\\equation(style: wide){a+b}\n\n"
        "\\table(style: both){\\row{a | b}}\n\n\\block(both){Text.}}\n";
    static const char nothing[] = "\\style(wide, align: justify)\n"
                                  "\\paginate(a){\\figure(style: wide){\\rectangle(width: 12pt, "
                                  "height: 12pt, fill: black)}}\n";
    static const char numbered[] =
        "\\style(e, align: end)\n\\paginate(a){\\equation(numbering: arabic, style: e){a+b}}\n";
    static const char *const property[] = {":1:14: warning:"};
    static const char *const name[] = {":2:29: "};
    static const char *const value[] = {":1:18: "};
    CHECK(compile_as(unused, "align-unused", ".pdf", "") == 0);
    CHECK(messages_at("align-unused", "no use of this style applies this property", property, 1));
    CHECK(compile_as(nothing, "align-nothing", ".pdf", "") == 3);
    CHECK(messages_at("align-nothing", "so it applies nothing here", name, 1));
    CHECK(compile_as(numbered, "align-numbered", ".pdf", "") == 3);
    CHECK(
        messages_at("align-numbered", "a numbered equation's number stands at the end", value, 1));
    puts("PASS a style's align that places nothing is told at the property, the name or the value");
    return true;
}

/* An object off its line stands across its column by its own `align` alone (LANGUAGE "Anchored
 * objects"), whatever the text around it is aligned by: within that text's indents and insets,
 * beside its marker and in its cell, and from the right in text set right to left. */
static bool objects_align_alone(void)
{
#define ALIGN_PAGE(options) \
    "\\document(margin:0.5in" options ")\n\\paginate(t,width:6in,height:4in){"
#define ALIGN_PICTURE \
    "width:1in,height:1in,fit:stretch,alt:\"A\"){\\image(\"resources/gradient.png\")}"

    static const struct
    {
        const char *name, *open, *close;
        double x[3]; /* Of a picture an inch wide, by its align: start, center and end. */
        bool every;  /* Each object, not the captioned figure alone. */
    } around[] = {
        {"text", ALIGN_PAGE(""), "", {0.5, 2.5, 4.5}, false},
        {"document", ALIGN_PAGE(",align:center"), "", {0.5, 2.5, 4.5}, false},
        {"center", ALIGN_PAGE("") "\\block(align:center){", "}", {0.5, 2.5, 4.5}, true},
        {"end", ALIGN_PAGE("") "\\block(align:end,protrusion:true){", "}", {0.5, 2.5, 4.5}, false},
        {"outside", ALIGN_PAGE("") "\\block(align:outside){", "}", {0.5, 2.5, 4.5}, false},
        {"justified", ALIGN_PAGE("") "\\block(align:full-justify){", "}", {0.5, 2.5, 4.5}, false},
        {"indents",
         ALIGN_PAGE("") "\\block(align:end,start-indent:1in,end-indent:0.5in){",
         "}",
         {1.5, 2.75, 4.0},
         false},
        {"inset", ALIGN_PAGE("") "\\block(align:center,inset:0.5in){", "}", {1.0, 2.5, 4.0}, false},
        {"item",
         ALIGN_PAGE("") "\\block(align:center){\\list{\\item{Words.\n\n",
         "}}}",
         {0.75, 2.625, 4.5},
         false},
        {"cell",
         ALIGN_PAGE("") "\\table(width:4in,cell-inset:0.1in){\\row{\\cell(align:end){",
         "} | b}}",
         {1.1, 1.5, 1.9},
         false},
        {"rtl", ALIGN_PAGE("") "\\block(direction:rtl){", "}", {4.5, 2.5, 0.5}, true},
        {"rtl-end",
         ALIGN_PAGE("") "\\block(direction:rtl,align:end,protrusion:true){",
         "}",
         {4.5, 2.5, 0.5},
         false},
    };

    static const char *const aligns[] = {"start", "center", "end", "left", "right"};
    static const char *const objects[][2] = {
        {"\\figure(align:", "){\\group(" ALIGN_PICTURE "\\caption{Cap}}"},
        {"\\group(anchor:above,align:", "," ALIGN_PICTURE "\n\nAfter."},
        {"\\group(anchor:top,align:", "," ALIGN_PICTURE "\n\nAfter."},
        {"\\group(anchor:above,wrap:jump,align:", "," ALIGN_PICTURE "\n\nAfter."},
    };

    bool good = true;
    for (size_t i = 0; i < sizeof(around) / sizeof(*around); ++i)
    {
        for (size_t o = 0; o < (around[i].every ? sizeof(objects) / sizeof(*objects) : 1); ++o)
        {
            for (size_t k = 0; k < 5; ++k)
            {
                char source[1024], name[64];
                /* The left is the start's place, or the end's where that is further left. */
                const bool swapped = around[i].x[0] > around[i].x[2];
                const double wanted = around[i].x[k < 3 ? k : (k == 4) != swapped ? 2 : 0];
                snprintf(source, sizeof(source), "%s%s%s%s%s}\n", around[i].open, objects[o][0],
                         aligns[k], objects[o][1], around[i].close);
                snprintf(name, sizeof(name), "align-%s-%zu-%s", around[i].name, o, aligns[k]);
                double x = 0;
                CHECK(picture_at(source, name, &x));
                if (x < wanted - 0.001 || x > wanted + 0.001)
                {
                    fprintf(stderr, "%s: picture at %f, wanted %f\n", name, x, wanted);
                    good = false;
                }
            }
        }
    }
#undef ALIGN_PICTURE
#undef ALIGN_PAGE
    CHECK(good);
    puts("PASS a picture stands across its column by its own align alone, left and right on those "
         "sides whatever the writing direction: in text aligned otherwise "
         "or set right to left, within indents and insets, in an item and in a cell");
    return true;
}

#endif
