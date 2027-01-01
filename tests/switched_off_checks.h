#ifndef LITRYN_SWITCHED_OFF_CHECKS_H
#define LITRYN_SWITCHED_OFF_CHECKS_H

/* What `none` switches off, read in PDF output. Included by test_pdf_reading.h after
 * document_pairs.h. */

/* A document drawn with an option as `none` is the document no one wrote the option in: over the
 * base of a style, over the paragraph's style, over the text round it, over the document's, on an
 * object's own option and from Lua. The same option as it was is drawn another way. */
static bool options_switched_off(void)
{
#define OFF_TEXT(head, options) \
    head "\\paginate(a, columns: 2){Before it stands a line.\n\n\\block(" options \
         "){Some words of a paragraph long enough to fill more lines than one of a " \
         "column.}\n\nAfter.}\n"
#define OFF_PLAIN(options) OFF_TEXT("\\style(q, font-size: 10pt" options ")\n", "style: q")
#define OFF_ROWS(name, option, on) \
    {name "-on", OFF_PLAIN(", " option ": " on), OFF_PLAIN(""), false}, \
        {name "-base", \
         OFF_TEXT("\\style(p, " option ": " on ")\n\\style(q, base: p, font-size: 10pt, " option \
                  ": none)\n", \
                  "style: q"), \
         OFF_PLAIN(""), true}
#define OFF_OWN(option, on) \
    OFF_TEXT("\\style(q, font-size: 10pt, " option ": " on ")\n", "style: q, " option ": none"), \
        OFF_PLAIN("")
#define OFF_INSIDE(option, on) \
    "\\paginate(a){\\format(" option ": " on "){\\format(" option ": none){Quiet words.}}}\n", \
        "\\paginate(a){Quiet words.}\n"
#define OFF_LUA(option, on) \
    "\\command(made, returns: inline){ return doc.format{" option \
    " = 'none', body = 'quiet'} }\n\\paginate(a){\\format(" option ": " on \
    "){Some (\\made) words.}}\n", \
        "\\paginate(a){\\format(" option ": " on "){Some (\\format(" option \
        ": none){quiet}) words.}}\n"
#define OFF_OBJECTS(own) \
    "\\paginate(a, columns: 2){Before.\n\n\\figure(kind: plate" own \
    "){\\rectangle(width: 12pt, height: 12pt, fill: black)\\caption{Quay.}}\n\n" \
    "\\table(width: 1in" own "){\\row{a | b}\\caption{Port.}}\n\n\\equation(e" own \
    "){a+b}\n\n\\rectangle(width: 12pt, height: 12pt, fill: black, anchor: above" own \
    ")\n\nAfter.}\n"
#define OFF_PAGES(document, own) \
    "\\document(" document ")\n\\artwork(mark){\\rectangle(x: 1in, y: 1in, width: 12pt, " \
    "height: 12pt, fill: black)}\n\\paginate(a" own "){One.\\break(page)Two.}\n"
    static const document_pair pairs[] = {
        OFF_ROWS("underline", "underline", "true"),
        OFF_ROWS("overline", "overline", "(paint: black, width: 1pt)"),
        OFF_ROWS("strike", "strike", "true"),
        OFF_ROWS("caps", "caps", "all"),
        OFF_ROWS("span", "span", "all"),
        OFF_ROWS("split", "split", "2"),
        {"span-own", OFF_OWN("span", "all"), true},
        {"split-own", OFF_OWN("split", "2"), true},
        {"underline-inside", OFF_INSIDE("underline", "true"), true},
        {"overline-inside", OFF_INSIDE("overline", "true"), true},
        {"strike-inside", OFF_INSIDE("strike", "true"), true},
        {"caps-inside", OFF_INSIDE("caps", "small"), true},
        {"underline-lua", OFF_LUA("underline", "true"), true},
        {"overline-lua", OFF_LUA("overline", "true"), true},
        {"strike-lua", OFF_LUA("strike", "true"), true},
        {"caps-lua", OFF_LUA("caps", "small"), true},
        {"objects-on", OFF_OBJECTS(", span: all"), OFF_OBJECTS(""), false},
        {"objects", OFF_OBJECTS(", span: none"), OFF_OBJECTS(""), true},
        {"decorations-on", OFF_PAGES("decorations: mark", ""), OFF_PAGES("", ""), false},
        {"decorations", OFF_PAGES("decorations: mark", ", decorations: none"), OFF_PAGES("", ""),
         true},
        {"decorations-list", OFF_PAGES("decorations: mark", ", decorations: []"), OFF_PAGES("", ""),
         true},
        {"decorations-first", OFF_PAGES("decorations: mark", ", decorations: (first: none)"),
         OFF_PAGES("", ", decorations: (first: [], rest: mark)"), true},
        {"decorations-rest", OFF_PAGES("decorations: mark", ", decorations: (rest: none)"),
         OFF_PAGES("", ", decorations: (first: mark)"), true},
    };

#undef OFF_TEXT
#undef OFF_PLAIN
#undef OFF_ROWS
#undef OFF_OWN
#undef OFF_INSIDE
#undef OFF_LUA
#undef OFF_OBJECTS
#undef OFF_PAGES
    CHECK(pairs_hold("off", pairs, sizeof(pairs) / sizeof(pairs[0])));
    puts("PASS none switches off lines, capitals, spans, splits and decorations written further "
         "out, in source and from Lua");
    return true;
}

#endif
