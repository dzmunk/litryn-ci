/* The Source caret stops of session_text_edits --stops (see stop_map). */
{"a      b", "||.....||"}, {"   \\strong{Hello}", "...........||||||."},
    {"Hello \n world", "||||||..||||||"}, {"Hello   \n    world", "||||||.......||||||"},
    {"   test", "...|||||"},
    {"A\xc3\xa9\xe2\x82\xac"
     "e\xcc\x81",
     "||.|..|..|"},
    {"a\\*b", "||.||"}, {"a\r\nb", "||.||"}, {"a\nb", "||||"}, {"a\rb", "||||"},
    {"Some important text.", "|||||||||||||||||||||"},
    {"a\\*b\nsoft\r\nline\rlast", "||.|||||||.||||||||||"},
    {"a\\strong{word}\\emph{next}z", "||.......|||||......|||||||"},
    {"word\n-- comment\n\nlast", "|||||............|||||"},
    /* A comment line inside a paragraph is a hole in its text: stops on both sides, none in it. */
    {"A\n-- c\nB", "||.....||"}, {"a\\strong{b\n-- [keep] \nc}d", "||.......||...........||||"},
    {"A\r\n  -- c\r\n-- d\r\nB", "||...............||"},
    /* Results of edits beside a comment line, each against the same edit without the comment:
     * as many stops, none in the comment lines (they read as one space, or nothing at a
     * paragraph's edge, so no edit doubles or drops a space). */
    {"AB\n-- c\n", "|||......"}, {"AB", "|||"}, {"AxyB\n-- c\nmore", "|||||.....|||||"},
    {"AxyB more", "||||||||||"}, {"\n-- c\n\\space()B", "......|.......||"},
    {"\\space()B", "|.......||"}, {"A\\space()\n-- c\n", "||.......|......"},
    {"A\\space()", "||.......|"}, {"z\n-- c\nAxyB\\strong{q}", "||.....|||||.......||."},
    {"z AxyB\\strong{q}", "|||||||.......||."}, {"a\\strong{bc\n-- c\n}", "||.......|||......."},
    {"a\\strong{bc}", "||.......|||."}, {"a\\strong{\n-- c\nB}d", "||.......|.....||||"},
    {"a\\strong{\nB}d", "||.......|||||"}, {"a\\strong{b\n-- c\n}d", "||.......||.....|||"},
    {"a\\strong{b\n}d", "||.......|||||"}, {"\n-- c\na\\strong{b}", "......||.......||."},
    {"a\\strong{b}", "||.......||."}, {"a\\strong{bc}d\n-- c\n", "||.......|||||......"},
    {"a\\strong{bc}d", "||.......|||||"},
    {"a\\strong{bc}\\emph{d}\n-- c\n", "||.......|||......||......."},
    {"a\\strong{bc}\\emph{d}", "||.......|||......||."},
    {"A\n-- c\n\\newline()\\space()B", "||...............|.......||"},
    {"A\\newline()\\space()B", "||.........|.......||"},
    {"A\\space()\\newline()\n-- c\nB", "||.......|...............||"},
    {"A\\space()\\newline()B", "||.......|.........||"}, {"AXB\n-- c\n", "||||......"},
    {"AXB", "||||"}, {"A\\newline()B\n-- c\n", "||.........||......"},
    {"A\\newline()B", "||.........||"},
    {"a\\strong{b\n-- c\n\\newline()\\space()c}d", "||.......||...............|.......||||"},
    {"a\\strong{b\\newline()\\space()c}d", "||.......||.........|.......||||"},
    {"A\n\n\n-- c\nB", "||.......||"}, {"A\n\nB", "||.||"},
    {"word $ math $ tail", "|||||||||||||||||||"}, {"\\blankline()", "|............"},
    {"a\\space()\\space()b", "||.......|.......||"}, {"abc", "||||"},
    {"plain \\strong{bold}", "|||||||.......|||||."},
    {"\\strong{\\emph{a\t \tb}}", "..............||..||.."}, {"a  \\!  b", "||.|.|.||"},
    {"Hello\\strong{   }", "||||||............"}, {"\xc2\xa0test\xc2\xa0", "|.|||||.|"},
    {"\\! \\\" \\# \\$ \\% \\& \\' \\) \\* \\+ \\, \\- \\. \\/ \\: \\; \\< \\= \\> \\? \\@ \\[ \\] "
     "\\^ \\_ \\` \\{ \\| \\} \\~",
     "|.||.||.||.||.||.||.||.||.||.||.||.||.||.||.||.||.||.||.||.||.||.||.||.||.||.||.||.||.||.|"},
    /* Stops stand at grapheme boundaries only: a base with two marks shaped apart, a Hebrew
     * letter with its points, a joiner opening a
     * paragraph (a cell of its own), a line separator (its break bridged). */
    {"e\xcc\x81\xcc\x81x", "|....||"}, {"\xd7\xa9\xd7\x81\xd7\x90", "|...|.|"},
    {"\xd7\xa9\xd7\x81\xd6\xb8\xd7\x90", "|.....|.|"},
    {"\xe2\x80\x8d"
     "ab",
     "|..|||"},
    /* So is a soft hyphen or a zero-width space that opens a paragraph or a forced break's line,
     * the paragraph's last too, where its hyphen shows; one with text before it is bridged. */
    {"a\n\n\\-", "||.|.|"}, {"a\\newline()\\-b", "||.........|.||"},
    {"a\\newline()\\-", "||.........|.|"}, {"a\\-b", "||.||"}, {"a\\-", "||.."},
    {"a\\newline()\xe2\x80\x8b"
     "b",
     "||.........|..||"},
    {"a\xe2\x80\xa8"
     "b",
     "||..||"},
    /* A grapheme across two texts (a mark opening a span after its base) is one caret unit,
     * however the face shapes it: no stop stands at the junction of its texts, and one stands
     * after it at a paragraph's end, in the span. Where the base has no precomposed form with the
     * mark (`b`) the face shapes two clusters, where it has one (`a`) one cluster: either way a
     * cell in each text, joined. */
    {"ab\\emph{\xcc\x81}", "||........|."}, {"ab\\underline{\xcc\x81}", "||.............|."},
    {"ab\\emph{\xcc\x81}\n\ncd", "||........|..|||"},
    {"ab\\underline{\xcc\x81}\n\ncd", "||.............|..|||"},
    {"xy a\\underline{\xcc\x81}", "||||.............|."}, {"ba\\emph{\xcc\x81}", "||........|."},
    {"ba\\underline{\xcc\x81}", "||.............|."},
    {"xy b\\underline{\xcc\x81}", "||||.............|."},
    {"xy a\\emph{\xcc\x81}", "||||........|."},
    /* Literal punctuation: `//`, backticks and dollars are text (no comment or code span in
     * prose), and an empty wrapper shows nothing. */
    {"word // comment\n\nlast", "||||||||||||||||.|||||"},
    {"word `raw` and $math$", "||||||||||||||||||||||"},
    {"word $ math $ tail", "|||||||||||||||||||"}, {"a\\strong{}b", "||........||"},
    /* A field (a note's mark, a `\\ref`, `\\page-number`, `\\page-count`) is one object of its
     * paragraph: a stop at each end of its construct, none inside, and one after it where it ends
     * its paragraph. */
    {"word and \\page-number", "||||||||||...........|"},
    {"word and \\page-count", "||||||||||..........|"},
    {"\\heading(t){T}\n\nsee \\ref(t) here", "............||..|||||......||||||"},
    /* A title whose copied label shows two of its source units as one (a picture the label drops
     * between two spaces): still one object. */
    {"\\heading(t){A \\rectangle(width:4pt,height:4pt,fill:black) B}\n\nsee \\ref(t, show: title) "
     "here",
     "............|||..........................................|||..|||||...................|||||"
     "|"},
    {"word\\endnote{n}", "|||||..........|"},
    {"word \\page-number tail", "||||||...........||||||"},
    {"\\page-number word", "|...........||||||"}, {"word\\footnote{n}", "|||||.........|||"},
    {"word\\footnote{n} more", "|||||.........||||||||"},
