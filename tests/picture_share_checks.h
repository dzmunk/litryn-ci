#ifndef LITRYN_PICTURE_SHARE_CHECKS_H
#define LITRYN_PICTURE_SHARE_CHECKS_H

/* Pictures as wide as a share of their column, read in PDF output. Included by test_pdf_reading.h
 * after document_pairs.h. */

/* An image's `width` in text as a percentage is that share of the measure its text has, wherever it
 * stands: in a line, on lines of its own, in a figure, a note, a margin, indented or inset text, an
 * item, a lane, a span and a cell, written or made in Lua. */
static bool picture_shares_taken(void)
{
#define SHARED(options) "\\image(\"resources/gradient.png\", width: " options ")"
#define SHARED_PAGE(columns, text) \
    "\\paginate(a, width: 5in, height: 6in, margin: 1in" columns "){Before.\n\n" text \
    "\n\nAfter it more words.}\n"
#define SHARED_TWO ", columns: 2, gutter: 0.2in"
/* The same document with the share and with the length it is. */
#define SHARED_ROW(name, columns, before, share, length, after) \
    {name, SHARED_PAGE(columns, before SHARED(share) after), \
     SHARED_PAGE(columns, before SHARED(length) after), true}
#define SHARED_LUA(width) \
    "\\command(made, returns: blocks){ return doc.figure{body = {doc.image{file = 'resources/" \
    "gradient.png', width = " width "}}} }\n" SHARED_PAGE("", "\\made")
    static const document_pair pairs[] = {
        {"natural", SHARED_PAGE("", SHARED("50%, anchor: above")),
         SHARED_PAGE("", "\\image(\"resources/gradient.png\", anchor: above)"), false},
        SHARED_ROW("above", "", "", "50%, anchor: above", "1.5in, anchor: above", ""),
        SHARED_ROW("whole", "", "", "100%, anchor: above", "3in, anchor: above", ""),
        SHARED_ROW("sum", "", "", "(20% + 30%), anchor: above", "1.5in, anchor: above", ""),
        SHARED_ROW("line", "", "A picture ", "10%", "0.3in", " in its line."),
        SHARED_ROW("figure", "", "\\figure{", "50%", "1.5in", "\\caption{Ramp.}}"),
        SHARED_ROW("caption-first", "", "\\figure{\\caption{Ramp.}", "50%", "1.5in", "}"),
        SHARED_ROW("start", "", "", "50%, anchor: above, align: start",
                   "1.5in, anchor: above, align: start", ""),
        SHARED_ROW("top", "", "", "50%, anchor: top", "1.5in, anchor: top", ""),
        SHARED_ROW("margin", "", "Words ", "10%, anchor: outside", "0.3in, anchor: outside",
                   " and more."),
        SHARED_ROW("free", "", "", "50%, anchor: free", "1.5in, anchor: free", " Words."),
        SHARED_ROW("wrap", "", "", "50%, anchor: above, align: start, wrap: bounds",
                   "1.5in, anchor: above, align: start, wrap: bounds", ""),
        SHARED_ROW("indents", "", "\\block(start-indent: 0.5in, end-indent: 0.5in){",
                   "50%, anchor: above", "1in, anchor: above", "}"),
        SHARED_ROW("inset", "", "\\block(fill: (gray: 90%), inset: 0.25in){", "50%, anchor: above",
                   "1.25in, anchor: above", "}"),
        SHARED_ROW("item", "", "\\list(start-indent: 0.5in){\\item{One.\n\n", "50%, anchor: above",
                   "1.25in, anchor: above", "}}"),
        SHARED_ROW("note", "", "A mark\\footnote{Its ", "50%", "1.375in", " note.}."),
        SHARED_ROW("column", SHARED_TWO, "", "50%, anchor: above", "0.7in, anchor: above", ""),
        SHARED_ROW("span", SHARED_TWO, "", "50%, anchor: above, span: all",
                   "1.5in, anchor: above, span: all", ""),
        SHARED_ROW("lanes", "", "\\block(split: 2, split-gutter: 0.2in){Lane ", "50%", "0.7in",
                   " text.}"),
        SHARED_ROW("cell", "",
                   "\\table(width: 2in, column-widths: 50%, cell-inset: 0.125in){\\row{", "50%",
                   "0.375in", " | b}}"),
        SHARED_ROW("cell-lines", "",
                   "\\table(width: 2in, column-widths: 50%, cell-inset: 0.125in){\\row{a | "
                   "\\cell{One.\n\n",
                   "50%, anchor: above", "0.375in, anchor: above", "}}}"),
        {"lua", SHARED_LUA("doc.percent(50)"), SHARED_LUA("1.5 * inch"), true},
        /* A PDF's page is drawn whole, then scaled to its share. */
        {"page", SHARED_PAGE("", "\\image(\"resources/leaflet.pdf\", pdf-page: 2, width: 50%)"),
         SHARED_PAGE("", "\\image(\"resources/leaflet.pdf\", pdf-page: 2)"), false},
    };

#undef SHARED
#undef SHARED_PAGE
#undef SHARED_TWO
#undef SHARED_ROW
#undef SHARED_LUA
    CHECK(pairs_hold("shares", pairs, sizeof(pairs) / sizeof(pairs[0])));
    puts("PASS an image as wide as a percentage of its column is as wide as that length, wherever "
         "it stands in text");
    return true;
}

#endif
