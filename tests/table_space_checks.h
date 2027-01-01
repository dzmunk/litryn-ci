#ifndef LITRYN_TABLE_SPACE_CHECKS_H
#define LITRYN_TABLE_SPACE_CHECKS_H

/* The space above and below a table, read in PDF output. Included by test_pdf_reading.h after
 * document_pairs.h. */

/* A table's `space-before` and `space-after` are the space round it with its caption, as those of
 * the paragraphs beside it would be: written on it, in its style or its base, in a `for:` style or
 * in Lua; in place of what a line at its edge adds; dropped at a column's top; its caption's own
 * first; and none of its cells'. */
static bool table_spaces_kept(void)
{
#define SPACED(head, above, own, rows, below) \
    head "\\paginate(a){\\block(space-after: " above "){Before.}\n\n\\table(width: 2in" own \
         "){" rows "}\n\n\\block(space-before: " below "){After.}}\n"
#define SPACED_ROWS "\\row{a | b}"
#define SPACED_BOTH ", space-before: 20pt, space-after: 30pt"
#define SPACED_STYLE(options) "\\style(t, " options ")\n"
#define SPACED_TEXT "\\row{\\cell{One.\n\nTwo.} | b}"
#define SPACED_LUA(own, rows) \
    "\\command(made, returns: blocks){ return doc.table{width = 2 * inch, " own "body = {" rows \
    "}} }\n\\paginate(a){\\block(space-after: 4pt){Before.}\n\n\\made\n\n" \
    "\\block(space-before: 0pt){After.}}\n"
    static const char both[] = SPACED("", "4pt", SPACED_BOTH, SPACED_ROWS, "0pt");
    static const document_pair pairs[] = {
        {"written", both, SPACED("", "4pt", "", SPACED_ROWS, "0pt"), false},
        {"beside", both,
         SPACED("", "24pt", ", space-before: 0pt, space-after: 0pt", SPACED_ROWS, "30pt"), true},
        {"style",
         SPACED(SPACED_STYLE("space-before: 20pt, space-after: 30pt"), "4pt", ", style: t",
                SPACED_ROWS, "0pt"),
         both, true},
        {"base",
         SPACED(
             SPACED_STYLE(
                 "space-before: 20pt, space-after: 30pt") "\\style(u, base: t, font-size: 1em)\n",
             "4pt", ", style: u", SPACED_ROWS, "0pt"),
         both, true},
        {"for",
         SPACED("\\style(for: \\table, space-before: 20pt, space-after: 30pt)\n", "4pt", "",
                SPACED_ROWS, "0pt"),
         both, true},
        {"over-style",
         SPACED(SPACED_STYLE("space-before: 2pt, space-after: 3pt"), "4pt",
                ", style: t" SPACED_BOTH, SPACED_ROWS, "0pt"),
         both, true},
        {"em",
         SPACED(SPACED_STYLE("font-size: 20pt"), "4pt",
                ", style: t, space-before: 1em, space-after: 1.5em", SPACED_ROWS, "0pt"),
         SPACED(SPACED_STYLE("font-size: 20pt"), "4pt", ", style: t" SPACED_BOTH, SPACED_ROWS,
                "0pt"),
         true},
        {"edge", SPACED("", "2pt", ", space-before: 0pt", SPACED_ROWS, "0pt"),
         SPACED("", "2pt", "", SPACED_ROWS, "0pt"), false},
        {"edge-lacks", SPACED("", "2pt", ", space-before: 4pt", SPACED_ROWS, "0pt"),
         SPACED("", "2pt", "", SPACED_ROWS, "0pt"), true},
        {"edge-below", SPACED("", "4pt", ", space-after: 6pt", SPACED_ROWS, "0pt"),
         SPACED("", "4pt", "", SPACED_ROWS, "0pt"), true},
        {"no-line", SPACED("", "4pt", ", stroke: none" SPACED_BOTH, SPACED_ROWS, "0pt"),
         SPACED("", "24pt", ", stroke: none", SPACED_ROWS, "30pt"), true},
        {"top", "\\paginate(a){\\table(width: 2in, space-before: 20pt){" SPACED_ROWS "}}\n",
         "\\paginate(a){\\table(width: 2in){" SPACED_ROWS "}}\n", true},
        {"caption-above",
         SPACED("", "4pt", ", space-before: 20pt", "\\caption{Port.}" SPACED_ROWS, "0pt"),
         SPACED("", "4pt", "", "\\caption(space-before: 20pt){Port.}" SPACED_ROWS, "0pt"), true},
        {"caption-below",
         SPACED("", "4pt", ", space-after: 30pt", SPACED_ROWS "\\caption{Port.}", "0pt"),
         SPACED("", "4pt", "", SPACED_ROWS "\\caption(space-after: 30pt){Port.}", "0pt"), true},
        {"caption-own",
         SPACED("", "4pt", ", space-after: 30pt", SPACED_ROWS "\\caption(space-after: 9pt){Port.}",
                "0pt"),
         SPACED("", "4pt", "", SPACED_ROWS "\\caption(space-after: 9pt){Port.}", "0pt"), true},
        {"cells",
         SPACED(SPACED_STYLE("space-before: 20pt, space-after: 30pt"), "4pt", ", style: t",
                SPACED_TEXT, "0pt"),
         SPACED("", "4pt", SPACED_BOTH, SPACED_TEXT, "0pt"), true},
        {"lua",
         SPACED_LUA("space_before = 20 * pt, space_after = 30 * pt, ",
                    "doc.row{body = {'a', 'b'}}"),
         both, true},
        {"lua-caption",
         SPACED_LUA("space_after = 30 * pt, ",
                    "doc.row{body = {'a', 'b'}}, doc.caption{body = 'Port.'}"),
         SPACED("", "4pt", ", space-after: 30pt", SPACED_ROWS "\\caption{Port.}", "0pt"), true},
    };

#undef SPACED
#undef SPACED_ROWS
#undef SPACED_BOTH
#undef SPACED_STYLE
#undef SPACED_TEXT
#undef SPACED_LUA
    CHECK(pairs_hold("spaces", pairs, sizeof(pairs) / sizeof(pairs[0])));
    puts("PASS a table's space-before and space-after stand round it and its caption, written on "
         "it, in its styles and from Lua, over what its edges add and never in its cells");
    return true;
}

#endif
