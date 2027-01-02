/* The rows of the value matrix (value_matrix.h), each written once, for a file that defines what it
 * takes of one: value_matrix.c what the product reads, tests/test_value_matrix.c what proves it.
 * Included where an array's elements stand; without a ROW it holds none.
 *
 * ROW(context, property, means, expected, inherits, omitted, default_text, basis, stage, probe,
 *     accepted, refused, words, names), of which litryn_value_row says what the product's parts
 *     are, and
 *   inherits   where a value comes from when the option is omitted (a chain of suppliers), or "no";
 *   basis      what a relative value (an em, a Ratio, a project path) is measured against, "" where
 *              the row admits none;
 *   stage      GRAPH where it is refused while the publishing graph is built, EVALUATION while the
 *              document is resolved and realized;
 *   probe      source with `@` where the value goes, the row's own resolver route: a complete
 *              document;
 *   accepted   S(KIND, spelling), one after another: each kind it admits, in range; every other
 *              kind must be refused;
 *   refused    REFUSED(...): spellings of admitted kinds that the range or closed set must refuse.
 */
#ifdef ROW
ROW("image", "alt",
    "What the picture shows, for readers who cannot see it; empty text marks decoration.",
    "a literal String describing this placement on a page or in text. A page description cannot "
    "contain U+0000. An empty string marks decoration. A page image with no description is an "
    "artifact in tagged PDF. An image in a group in text describes the group, unless the group has "
    "an `alt` of its own. An image inside an artwork definition takes no description",
    "no", DERIVED, "absent", "", GRAPH, IMAGE("alt:@"), S(STRING, "\"The river bend\""),
    REFUSED("\"A\\u{0}B\""), "", "")
ROW("image", "file", "The picture to place, a file of the project.",
    "a String, the subject: a relative project path ending in .png, .jpg, .jpeg, .tif, .tiff, "
    ".pdf or .svg, "
    "leaving neither the project nor a link",
    "no", REQUIRED, "required", "the project", GRAPH,
    "\\page(p,width:8in,height:9in){\\image(@,x:0in,y:0in,width:1in)}", S(STRING, "\"f.png\""),
    REFUSED("\"../f.png\"", "\"/f.png\"", "\"f.gif\"", "\"g.png\""), "", "image file")
ROW("image", "sha256", "The file's checksum, so that a changed file is noticed instead of used.",
    "a String of 64 lowercase hexadecimal digits, checked against the bytes of its file", "no",
    DERIVED, "unpinned: the bytes the file holds", "", GRAPH,
    "\\page(p,width:8in,height:9in){\\image(\"f.png\",x:0in,y:0in,width:1in,sha256:@)}",
    S(STRING, "\"685f859a5ad2fc0616c32a210731bd88910ce8629836e8f7206fa1473897164e\""),
    REFUSED("\"29A7\"", "\"29a7018abc5f0e74408871edfd56a50325dddab82f8aea8471f01075f64a87f7\""), "",
    "")
ROW("image", "pdf-page", "Which page of the PDF to show.",
    "a whole Number from 1: the page of a PDF the image shows, at most its page count; on a PDF "
    "only",
    "no", WRITTEN, "1", "", GRAPH,
    "\\page(p,width:8in,height:9in){\\image(\"f.pdf\",x:0in,y:0in,pdf-page:@)}", S(INTEGER, "2"),
    REFUSED("0", "3", "1.5", "\"2\""), "", "number")
ROW("image", "pdf-box", "Which of the PDF page's boxes to show.",
    "the Symbol `crop`, `art`, `trim`, `bleed` or `media`: the page's box the image shows, within "
    "its media box; on a PDF only; an absent art, trim or bleed box is the crop box, an absent "
    "crop box the media box",
    "no", WRITTEN, "crop", "", GRAPH,
    "\\page(p,width:8in,height:9in){\\image(\"f.pdf\",x:0in,y:0in,pdf-box:@)}", S(SYMBOL, "trim"),
    REFUSED("page", "\"crop\""), "crop, art, trim, bleed, media", "")
ROW("font", "family", "The name that `font-family` selects the font by.",
    "a String, the subject: the name `font-family` selects", "no", REQUIRED, "required", "", GRAPH,
    "\\font(@,file:\"f.ttf\")", S(STRING, "\"House Serif\""), REFUSED("\"\""), "", "")
ROW("font", "font-weight", "The weight of the file's letters: 400 is regular, 700 bold.",
    "a whole number from 100 to 900, the face's weight, matched exactly by text's `font-weight`; "
    "omitted, 400 for a static face and every weight its axis covers for a variable one",
    "no", FONT, "the face's: 400 for a static face, its axis's weights for a variable one", "",
    GRAPH, "\\font(\"F\",file:\"f.ttf\",font-weight:@)",
    S(INTEGER, "700") S(INTEGER, "530") S(INTEGER, "100") S(INTEGER, "900"),
    REFUSED("heavy", "0", "99", "901", "1000"), "", "number")
ROW("font", "italic", "Whether the file's letters are italic.", "a Boolean; false when omitted",
    "no", WRITTEN, "false", "", GRAPH, "\\font(\"F\",file:\"f.ttf\",italic:@)", S(BOOLEAN, "true"),
    REFUSED("yes"), "", "")
ROW("font", "font-width", "The width of the file's letters, as a share of the normal width.",
    "a Ratio from 1% to 1000% in tenths of a percent, as text's `font-width`: the face's width; "
    "omitted, 100% for a static face and every width its axis covers for a variable one",
    "no", FONT, "the face's: 100% for a static face, its axis's widths for a variable one", "",
    GRAPH, "\\font(\"F\",file:\"f.ttf\",font-width:@)", S(RATIO, "75%"),
    REFUSED("0%", "75.25%", "condensed"), "", "number")
ROW("font", "file", "The font file, a file of the project.",
    "a String: a relative project path ending in .ttf or .otf, or .ttc or .otc for a collection",
    "no", REQUIRED, "required", "the project", GRAPH, "\\font(\"F\",file:@)",
    S(STRING, "\"f.ttf\""), REFUSED("\"f.woff\"", "\"../f.ttf\""), "", "font file")
ROW("font", "sha256", "The file's checksum, so that a changed file is noticed instead of used.",
    "a String of 64 lowercase hexadecimal digits, checked against the bytes of its file", "no",
    DERIVED, "unpinned: the bytes the file holds", "", GRAPH,
    "\\font(\"F\",file:\"f.ttf\",sha256:@)",
    S(STRING, "\"2d711642b726b04401627ca9fbac32f5c8530fb1903cc4db02258717921a4881\""),
    REFUSED("\"29A7\""), "", "")
ROW("font", "index", "Which font of a collection file to use, counted from 0.",
    "a whole number from 0: the face of a collection its file holds, counting from 0; 0 for a "
    "single face's file",
    "no", WRITTEN, "0", "", GRAPH, "\\font(\"F\",file:\"f.ttc\",index:@)",
    S(INTEGER, "0") S(INTEGER, "2"), REFUSED("first", "-1", "1.5"), "", "number")
ROW("value", "value", "What the name stands for.",
    "a quantity expression over numbers, angles and other shared values; em and percent stay "
    "unresolved until a field reads them; a string or a number, shown as text where its name is "
    "written as a command; a record, its fields read as `name.field`; a list; or a geometry call, "
    "an outline drawn by writing its name as a command",
    "no", REQUIRED, "required", "the field that reads it", GRAPH, "\\let(v:@)",
    S(INTEGER, "2") S(FRACTION, "0.5") S(LENGTH, "1pt") S(EM, "2em") S(RATIO, "5%")
        S(ANGLE, "15deg") S(STRING, "\"Third edition\"") S(SYMBOL, "black") S(COLOR, "#0a0ac8")
            S(RECORD, "(width:1in)") S(LIST, "[1,2]")
                S(GEOMETRY, "\\ellipse(width:1in,height:1in)"),
    REFUSED("1 + 1pt", "5% + 1pt", "1in / 0", "1deg + 1"), "black, white, paper, registration",
    "number, colour, gradient, line, \\rectangle, \\ellipse, \\path, \\union, \\intersect, "
    "\\subtract")
/* Presentation: \format(...) and \style(...). */
ROW("text", "font-family", "The font. In a list, each character takes the first font that has it.",
    "a String naming a family, or a list of them in order: each character takes the first "
    "family with a face holding it, then the release fallback (LANGUAGE \"Selection\")",
    inherit, INHERITED, "Tinos", "", EVALUATION, STORY("\\format(font-family:@){x}"),
    S(STRING, "\"Tinos\"") S(LIST, "[\"Tinos\"]"), REFUSED("\"a\\nb\"", "[]", "[\"Tinos\", 1]"), "",
    "family")
ROW("text", "underline",
    "A line under the text: `true`, a colour, or a line with its own width and dashes.",
    "none, true, or a line: a paint (a colour, a tint, or a gradient spanning the frame the "
    "text stands in, as gradient text's does), a `\\let` line's name or a record of `paint`, "
    "`width` (a positive length, an em the text's own; without it the face's, its text-stroke "
    "along its edges), `offset` (from the baseline down to the line's centre, an em too), "
    "`dash` (on and off lengths from each run's start) and `skip` (a Boolean: cut round each "
    "glyph's ink it crosses, the default, or `false`, whole), merging by part with the underline "
    "it overrides; `true` is the face's line in the text's colour, its gradient too; cut round "
    "descenders unless `skip: false`, never over Han, kana, Bopomofo or Hangul; inherited",
    inherit, WRITTEN, "none", "", EVALUATION, STORY("\\format(underline:@){x}"),
    S(BOOLEAN, "true") S(NONE, "none") S(SYMBOL, "black") S(RECORD, "(r:0,g:0,b:0)")
        S(COLOR, "#000000") S(RECORD, "(paint:black,width:0.5pt,offset:2pt)")
            S(RECORD, "(width:0.1em,offset:0.2em)") S(RECORD, "(paint:black,dash:[1pt,1pt])")
                S(RECORD, "(skip:false)"),
    REFUSED("false", "yes", "(width:0pt)", "(cap:round)", "(skip:1)"),
    "black, white, paper, registration", "colour, gradient, line")
ROW("text", "overline",
    "A line above the text: `true`, a colour, or a line with its own width and dashes.",
    "none, true, or a line as `underline` takes it (its offset from the baseline down, so above "
    "it negative; `skip` too, cut round the ink it crosses unless `false`), merging by part with "
    "the overline it overrides; `true` is the face's line at the ascender in the text's colour; "
    "inherited",
    inherit, WRITTEN, "none", "", EVALUATION, STORY("\\format(overline:@){x}"),
    S(BOOLEAN, "true") S(NONE, "none") S(SYMBOL, "black") S(COLOR, "#0a0ac8")
        S(RECORD, "(paint:black,width:0.5pt,offset:-9pt)") S(RECORD, "(dash:[2pt,1pt])")
            S(RECORD, "(skip:false,offset:-9pt)"),
    REFUSED("false", "yes", "(width:0pt)", "(join:round)"), "black, white, paper, registration",
    "colour, gradient, line")
ROW("text", "strike",
    "A line through the text: `true`, a colour, or a line with its own width and dashes.",
    "none, true, or a line as `underline` takes it but `skip` (a strike is never cut) (its offset "
    "from the baseline down, so above it negative), merging by part with the strike it "
    "overrides; `true` is the face's strike "
    "from its OS/2 metrics in the text's colour, as `\\strike{…}` writes it; inherited",
    inherit, WRITTEN, "none", "", EVALUATION, STORY("\\format(strike:@){x}"),
    S(BOOLEAN, "true") S(NONE, "none") S(SYMBOL, "black") S(COLOR, "#0a0ac8")
        S(RECORD, "(paint:black,width:1pt,offset:-3pt,dash:[3pt,1.5pt])"),
    REFUSED("false", "yes", "(width:0pt)", "(start:arrow)", "(skip:false)"),
    "black, white, paper, registration", "colour, gradient, line")
ROW("text", "overprint",
    "Which of the text's paints print over what lies under them instead of replacing it.",
    "none, fill, stroke or both: which of the text's paints print over what is under them in "
    "the PDF, its fill or its text-stroke; unset, text in the built-in black overprints its "
    "fill and other text knocks out; `none` knocks out even the built-in black; inherited apart "
    "from the colour; a drawn shape's object style reads the same name",
    inherit, DERIVED, "unset: the built-in black overprints its fill, other colours knock out", "",
    EVALUATION, STORY("\\format(overprint:@){x}"),
    S(SYMBOL, "fill") S(SYMBOL, "both") S(SYMBOL, "stroke") S(NONE, "none"),
    REFUSED("maybe", "true", "1"), "fill, stroke, both", "")
ROW("text", "text-stroke", "A line drawn along the letters' outlines.",
    "none, a paint, or a line of `paint`, `width` (1pt) and `join` (miter, round or bevel), "
    "merging by part with the stroke it overrides: the glyphs' outlines stroked over their fill "
    "by a pen of that width on the page (an em the text's own), whatever the glyph's own scale, "
    "and its lines along their edges, but those with a width of their own; without a paint, in "
    "the text's colour; one colour, never a gradient (gradient text's stroke takes a paint of its "
    "own); it overprints where `overprint` is stroke or both; inherited",
    inherit, WRITTEN, "none", "", EVALUATION, STORY("\\format(text-stroke:@){x}"),
    S(SYMBOL, "black") S(COLOR, "#0a0ac8") S(RECORD, "(paint:black,width:0.5pt)")
        S(RECORD, "(width:1pt,join:round)") S(RECORD, "(width:0.05em)") S(NONE, "none"),
    REFUSED("true", "(width:0pt)", "(dash:[1pt,1pt])", "\\linear-gradient([black,white])"),
    "black, white, paper, registration", "colour, line")
ROW("text", "text-stroke.paint", "The colour the letters' outlines are drawn in.",
    "a colour or a tint, never a gradient, or none", "no", DERIVED, "the text's colour", "",
    EVALUATION, STORY("\\format(text-stroke:(width:1pt,paint:@)){x}"),
    S(SYMBOL, "black") S(RECORD, "(r:0,g:0,b:0)") S(COLOR, "#000000"),
    REFUSED("1pt", "\\linear-gradient([black,white])"), "black, white, paper, registration",
    "colour")
ROW("text", "baseline-shift", "Raises the text above its line; a negative length lowers it.",
    "a Length, absolute from -1000pt to 1000pt and em from -100em to 100em: the glyphs and the "
    "lines drawn with them raised (negative: lowered) from the baseline, never the line's "
    "extents; zero is none",
    inherit, WRITTEN, "0pt", "em: the text's own font size", EVALUATION,
    STORY("\\format(baseline-shift:@){x}"), S(LENGTH, "3pt") S(EM, "-0.2em"),
    REFUSED("1001pt", "101em", "50%"), "", "number")
ROW("text", "horizontal-scale", "Makes the letters wider or narrower, their height unchanged.",
    "a Ratio from 1% to 1000%: each glyph's width and advance scaled, its height kept, so lines "
    "break on the scaled widths; 100% is none",
    inherit, WRITTEN, "100%", "ratio: the glyph's own width", EVALUATION,
    STORY("\\format(horizontal-scale:@){x}"), S(RATIO, "80%"), REFUSED("0%", "1001%", "1pt"), "",
    "number")
ROW("text", "vertical-scale", "Makes the letters taller or shorter, their width unchanged.",
    "a Ratio from 1% to 1000%: each glyph's height scaled from its baseline, its advance and the "
    "line's extents kept; 100% is none",
    inherit, WRITTEN, "100%", "ratio: the glyph's own height", EVALUATION,
    STORY("\\format(vertical-scale:@){x}"), S(RATIO, "150%"), REFUSED("0%", "1001%", "2"), "",
    "number")
ROW("text", "slant", "Leans the letters by an angle, for a font that has no italic.",
    "an Angle from -85deg to 85deg: each glyph sheared about its baseline, positive leaning "
    "forward, its advance kept; zero is none",
    inherit, WRITTEN, "0deg", "", EVALUATION, STORY("\\format(slant:@){x}"), S(ANGLE, "12deg"),
    REFUSED("86deg", "-90deg", "12"), "", "number")
ROW("text", "font-width",
    "A narrower or wider version of the font, where it has one; 100% is normal.",
    "a Ratio from 1% to 1000% in tenths of a percent (100% normal): a declared face of that "
    "width, or a variable face whose width axis covers it",
    inherit, WRITTEN, "100%", "", EVALUATION, STORY("\\format(font-width:@){x}"), S(RATIO, "87.5%"),
    REFUSED("0%", "1001%", "87.55%", "2"), "", "number")
ROW("text", "color", "The colour of the text, or a gradient across it.",
    "a colour: a record of `r`, `g` and `b` (each a whole number from 0 to 255), of `c`, `m`, "
    "`y` and `k` (shares), of `l`, `a` and `b` (Lab), `(gray: 40%)`, a spot ink `(spot: "
    "\"Name\", fallback: CMYK)`, a built-in colour's name, a `\\let` colour or "
    "`\\tint(colour, amount: 40%)`, or a gradient, named or in place, spanning the box of the "
    "frame the text stands in (its lines in its colour paint the gradient; its text-stroke "
    "needs a paint of its own); the built-in black, which overprints, when no one sets it",
    inherit, DERIVED, "the built-in black, which overprints", "", EVALUATION,
    STORY("\\format(color:@){x}"),
    S(RECORD, "(r:10,g:20,b:30)") S(COLOR, "#0a141e") S(SYMBOL, "black")
        S(RECORD, "(c:10%,m:20%,y:0%,k:5%)") S(RECORD, "(l:60,a:30,b:-40)"),
    REFUSED("plum", "(r:256,g:0,b:0)", "(r:1,g:2)", "(c:120%,m:0%,y:0%,k:0%)", "(spot:\"Ink\")",
            "\\linear-gradient([(c:1%,m:0%,y:0%,k:0%),(r:1,g:2,b:3)])"),
    "black, white, paper, registration", "colour, gradient")
ROW("text", "caps", "Sets the letters as small capitals or as capitals.",
    "none, small, all-small or all (letters set as capitals)", inherit, WRITTEN, "none", "",
    EVALUATION, STORY("\\format(caps:@){x}"), S(SYMBOL, "all") S(NONE, "none"),
    REFUSED("default", "loud"), "small, all-small, all", "")
ROW("text", "digits",
    "Digits as tall as capitals (`lining`), or rising and falling like letters (`oldstyle`).",
    "default, lining or oldstyle", inherit, WRITTEN, "default", "", EVALUATION,
    STORY("\\format(digits:@){x}"), S(SYMBOL, "oldstyle"), REFUSED("tall"),
    "default, lining, oldstyle", "")
ROW("text", "digit-spacing",
    "Digits all of one width, for columns (`tabular`), or each of its own (`proportional`).",
    "default, proportional or tabular", inherit, WRITTEN, "default", "", EVALUATION,
    STORY("\\format(digit-spacing:@){x}"), S(SYMBOL, "tabular"), REFUSED("wide"),
    "default, proportional, tabular", "")
ROW("text", "ligatures", "Joins letters such as f and i into one shape, where the font has it.",
    "a Boolean; true is the face's default", inherit, WRITTEN, "true", "", EVALUATION,
    STORY("\\format(ligatures:@){x}"), S(BOOLEAN, "false"), REFUSED("never"), "", "")
ROW("text", "discretionary-ligatures", "Turns on the font's ornamental joined letters.",
    "a Boolean", inherit, WRITTEN, "false", "", EVALUATION,
    STORY("\\format(discretionary-ligatures:@){x}"), S(BOOLEAN, "true"), REFUSED("some"), "", "")
ROW("text", "kerning",
    "How the space between two letters is adjusted: as the font says, by their shape, or not.",
    "metrics, none or optical (spacing read from the letters' outlines)", inherit, WRITTEN,
    "metrics", "", EVALUATION, STORY("\\format(kerning:@){x}"),
    S(SYMBOL, "metrics") S(NONE, "none") S(SYMBOL, "optical"), REFUSED("optically"),
    "metrics, optical", "")
ROW("text", "fractions", "Sets numbers with a slash, such as 1/2, as fractions.", "a Boolean",
    inherit, WRITTEN, "false", "", EVALUATION, STORY("\\format(fractions:@){x}"),
    S(BOOLEAN, "true"), REFUSED("half"), "", "")
ROW("text", "ordinals", "Raises the letters in 1st or 2nd, where the font has them.", "a Boolean",
    inherit, WRITTEN, "false", "", EVALUATION, STORY("\\format(ordinals:@){x}"), S(BOOLEAN, "true"),
    REFUSED("first"), "", "")
ROW("text", "swash", "Turns on the font's letters with flourishes.", "a Boolean", inherit, WRITTEN,
    "false", "", EVALUATION, STORY("\\format(swash:@){x}"), S(BOOLEAN, "true"), REFUSED("curly"),
    "", "")
ROW("text", "tracking", "Adds the same space after every letter; a negative one tightens the text.",
    "an em Length from -0.1em to 1em: fixed letter spacing after each cluster but a word space "
    "and its line's last, never scaled; zero is none",
    inherit, WRITTEN, "0em", "em: the text's own font size", EVALUATION,
    STORY("\\format(tracking:@){x}"), S(EM, "0.05em"), REFUSED("1.5em", "-0.2em"), "", "number")
ROW("text", "math-font", "The font that maths is set in.",
    "a String naming a declared family whose face has an OpenType MATH table: the face maths is "
    "set in",
    inherit, DERIVED, "the release's maths face, STIX Two Math", "", EVALUATION,
    STORY("\\format(math-font:@){x}"), S(STRING, "\"STIX Two Math\""), REFUSED("\"a\\nb\""), "",
    "family")
ROW("text", "language", "The language of the text, which chooses its hyphenation and letter forms.",
    "a String or unqualified Symbol language tag", inherit, WRITTEN, "\"en-US\"", "", EVALUATION,
    STORY("\\format(language:@){x}"), S(STRING, "\"en-us\"") S(SYMBOL, "en-us"),
    REFUSED("\"not a tag\""), "*", "")
ROW("text", "font-weight", "How bold the letters are: 400 is regular, 700 bold.",
    "a whole number from 1 to 1000 (400 regular, 700 bold): a declared face of that weight, or "
    "a variable face whose weight axis covers it",
    inherit, WRITTEN, "400", "", EVALUATION, STORY("\\format(font-weight:@){x}"),
    S(INTEGER, "700") S(INTEGER, "530"), REFUSED("0", "1001", "-700", "450.5"), "", "number")
ROW("text", "italic", "Sets the text in italics; `toggle` makes it upright inside italic text.",
    "a Boolean, or toggle: italic over upright text, upright inside italic", inherit, WRITTEN,
    "false", "", EVALUATION, STORY("\\format(italic:@){x}"),
    S(BOOLEAN, "false") S(SYMBOL, "toggle"), REFUSED("flip"), "toggle", "")
ROW("named text", "font-size", "The size of the letters.",
    "a positive Length; em is the receiving font size", inherit, WRITTEN, "12pt",
    "em: parent font size", EVALUATION, PROPERTY("font-size"), S(LENGTH, "12pt") S(EM, "2em"),
    REFUSED("0pt"), "", "number")
/* Paragraph settings. */
ROW("paragraph", "leading", "The distance from one line to the next.",
    "a positive Length, absolute or in em of each line's largest text, inherited as written "
    "(LANGUAGE §6)",
    inherit, DERIVED, "1.2em, a line growing for taller content",
    "em: the line's largest font size", GRAPH, PARAGRAPH("leading"),
    S(LENGTH, "14pt") S(EM, "1.4em"), REFUSED("0pt", "-1pt", "0em"), "", "number")
ROW("paragraph", "space-before", "The space above the paragraph.",
    "a nonnegative Length, absolute or in em of the paragraph's own font size, inherited as "
    "written (LANGUAGE §6)",
    inherit, DERIVED,
    "0pt; a heading's 12pt, a caption's and an equation's 6pt, a contents' "
    "entries' 0pt",
    "em: its own font size", GRAPH, PARAGRAPH("space-before"), S(LENGTH, "6pt") S(EM, "0.5em"),
    REFUSED("-1pt", "-0.5em"), "", "number")
ROW("paragraph", "space-after", "The space below the paragraph.",
    "a nonnegative Length, absolute or in em of the paragraph's own font size, inherited as "
    "written (LANGUAGE §6)",
    inherit, DERIVED,
    "6pt; a caption's 12pt (6pt above its picture or rows), an equation's "
    "12pt, a contents' entries' 2pt",
    "em: its own font size", GRAPH, PARAGRAPH("space-after"), S(LENGTH, "6pt") S(EM, "0.5em"),
    REFUSED("-1pt", "-0.5em"), "", "number")
ROW("composition", "composer",
    "Chooses the line breaks for the whole paragraph at once, or line by line.",
    "the Symbol paragraph or line", inherit, WRITTEN, "paragraph", "", EVALUATION,
    "\\style(s,composer:@)\n" STORY("\\block(s){x}"), S(SYMBOL, "line"), REFUSED("best"),
    "paragraph, line", "")
ROW("paragraph", "break-before",
    "Starts the element, its first paragraph, in a new column, frame or page.",
    "none or the Symbol column, frame, page, left or right (left and right with a binding)",
    inherit, WRITTEN, "none", "", GRAPH, PARAGRAPH("break-before"),
    S(NONE, "none") S(SYMBOL, "page"), REFUSED("story"), "column, frame, page, left, right", "")
ROW("paragraph", "keep-with-next",
    "How many lines of the next paragraph must follow in the same column.",
    "a whole number: the next paragraph's first lines kept in the column of this one's last "
    "line, all of them when it has fewer; 0 keeps none; a heading's is 1 unless set (LANGUAGE "
    "§6)",
    inherit, WRITTEN, "0", "", GRAPH, PARAGRAPH("keep-with-next"), S(INTEGER, "2"),
    REFUSED("1.5", "true", "1pt"), "", "number")
ROW("paragraph", "keep-together", "Keeps all lines of the paragraph in one column.",
    "a Boolean: its lines stand in one column, unless its keep group opens at a column's top "
    "(LANGUAGE §6)",
    inherit, WRITTEN, "false", "", GRAPH, PARAGRAPH("keep-together"), S(BOOLEAN, "true"),
    REFUSED("1", "all"), "", "")
ROW("paragraph", "balance-lines",
    "Makes the paragraph's lines about equally long, as for a heading.",
    "a Boolean: a ragged paragraph's lines, at the fewest lines, as even as they can be; a "
    "heading's is true unless set (LANGUAGE §6)",
    inherit, WRITTEN, "false", "", GRAPH, PARAGRAPH("balance-lines"), S(BOOLEAN, "true"),
    REFUSED("1", "even"), "", "")
ROW("paragraph", "orphans",
    "The fewest lines left at the foot of a column when the paragraph breaks across two.",
    "a whole number from 0 to 8: the fewest lines before a split, 0 or 1 for any (LANGUAGE §6)",
    inherit, WRITTEN, "2", "", GRAPH, PARAGRAPH("orphans"), S(INTEGER, "3") S(INTEGER, "0"),
    REFUSED("9", "-1"), "", "number")
ROW("paragraph", "widows",
    "The fewest lines carried to the next column when the paragraph breaks across two.",
    "a whole number from 0 to 8: the fewest lines after a split, 0 or 1 for any (LANGUAGE §6)",
    inherit, WRITTEN, "2", "", GRAPH, PARAGRAPH("widows"), S(INTEGER, "3") S(INTEGER, "0"),
    REFUSED("9", "-1"), "", "number")
/* Composition. Each range part is an absolute Ratio; a merged record keeps min <= desired <=
 * max (the default desired values are 100%, 100% and 0%). */
ROW("composition", "align", "Which side the lines keep to, or `justify` to fill the whole width.",
    "the Symbol start, justify (a justified paragraph's last line at the start), center, end, "
    "center-justify (its last line centred), end-justify (its last line at the end), "
    "full-justify (every line justified, the last too), outside, inside, left or right",
    inherit, WRITTEN, "start", "", EVALUATION,
    "\\style(basic,align:@)\n\\document(style:basic)\n" STORY("x"),
    S(SYMBOL, "start") S(SYMBOL, "center") S(SYMBOL, "end") S(SYMBOL, "justify")
        S(SYMBOL, "center-justify") S(SYMBOL, "end-justify") S(SYMBOL, "full-justify")
            S(SYMBOL, "outside") S(SYMBOL, "inside") S(SYMBOL, "left") S(SYMBOL, "right"),
    REFUSED("middle", "justify-all"),
    "start, justify, center, end, center-justify, end-justify, full-justify, outside, inside, "
    "left, right",
    "")
ROW("composition", "direction",
    "Whether the paragraph is written from left to right or from right to left.",
    "the Symbol ltr or rtl: the paragraph's writing direction, from its text when none is written",
    inherit, DERIVED, "from its text: its first strong letter", "", EVALUATION,
    "\\style(basic,direction:@)\n\\document(style:basic)\n" STORY("x"),
    S(SYMBOL, "ltr") S(SYMBOL, "rtl"), REFUSED("auto", "left"), "ltr, rtl", "")
ROW("composition", "hyphenate", "Whether words may be hyphenated at the end of a line.",
    "a Boolean", inherit, WRITTEN, "true", "", EVALUATION, COMPOSITION("", "hyphenate", ""),
    S(BOOLEAN, "true"), REFUSED(NULL), "", "")
ROW("composition", "word-spacing",
    "How far the spaces between words may shrink and grow to fill a line.",
    "a record of min, desired and max, each merging by name", inherit, WRITTEN,
    "(min: 80%, desired: 100%, max: 133%)", "", EVALUATION, COMPOSITION("", "word-spacing", ""),
    S(RECORD, "()"), REFUSED(NULL), "", "")
ROW("composition", "word-spacing.min", "The narrowest a space between words may become.",
    "a Ratio from 50% to 200% of each space's natural advance, in whole percents, at most the "
    "desired value",
    inherit, WRITTEN, "80%", "ratio: natural space advance", EVALUATION,
    COMPOSITION("word-spacing:(", "min", ")"), S(RATIO, "75%"),
    REFUSED("49%", "101%", "75.5%", "-50%"), "", "")
ROW("composition", "word-spacing.desired", "The space between words that lines aim for.",
    "a Ratio from 50% to 200% of each space's natural advance, in whole percents, from min to "
    "max",
    inherit, WRITTEN, "100%", "ratio: natural space advance", EVALUATION,
    COMPOSITION("word-spacing:(", "desired", ")"), S(RATIO, "90%") S(RATIO, "133%"),
    REFUSED("79%", "134%", "90.5%"), "", "")
ROW("composition", "word-spacing.max", "The widest a space between words may become.",
    "a Ratio from 50% to 200% of each space's natural advance, in whole percents, at least the "
    "desired value",
    inherit, WRITTEN, "133%", "ratio: natural space advance", EVALUATION,
    COMPOSITION("word-spacing:(", "max", ")"), S(RATIO, "150%"), REFUSED("99%", "201%", "150.5%"),
    "", "")
ROW("composition", "glyph-scaling", "How far the letters may narrow and widen to fill a line.",
    "a record of min, desired and max, each merging by name", inherit, WRITTEN,
    "(min: 100%, desired: 100%, max: 100%)", "", EVALUATION, COMPOSITION("", "glyph-scaling", ""),
    S(RECORD, "()"), REFUSED(NULL), "", "")
ROW("composition", "glyph-scaling.min", "The narrowest the letters may become.",
    "a Ratio from 98% to 102% of each glyph's natural advance, to 0.0001%, at most the desired "
    "value",
    inherit, WRITTEN, "100%", "ratio: natural glyph advance", EVALUATION,
    COMPOSITION("glyph-scaling:(", "min", ")"), S(RATIO, "99.9999%"),
    REFUSED("97.9999%", "100.0001%", "99.99999%"), "", "")
ROW("composition", "glyph-scaling.desired", "The letter width that lines aim for.",
    "the Ratio 100%: desired glyph scaling other than 100% is not implemented", inherit, WRITTEN,
    "100%", "ratio: natural glyph advance", EVALUATION,
    "\\style(basic, align:justify, glyph-scaling:(min:98%, desired:@, max:102%))\n"
    "\\document(style: basic)\n" STORY("x"),
    S(RATIO, "100%"), REFUSED("99%", "101.5%", "97.9999%", "100.00001%"), "", "")
ROW("composition", "glyph-scaling.max", "The widest the letters may become.",
    "a Ratio from 98% to 102% of each glyph's natural advance, to 0.0001%, at least the desired "
    "value",
    inherit, WRITTEN, "100%", "ratio: natural glyph advance", EVALUATION,
    COMPOSITION("glyph-scaling:(", "max", ")"), S(RATIO, "101%"),
    REFUSED("99.9999%", "102.0001%", "100.00001%"), "", "")
ROW("composition", "letter-spacing",
    "How far the space between letters may shrink and grow to fill a line.",
    "a record of min, desired and max, each merging by name; the same space after every letter is "
    "`tracking`",
    inherit, WRITTEN, "(min: 0%, desired: 0%, max: 0%)", "", EVALUATION,
    COMPOSITION("", "letter-spacing", ""), S(RECORD, "()"), REFUSED(NULL), "", "")
ROW("composition", "letter-spacing.min", "The least space between letters.",
    "a Ratio from -5% to 5% of the face's own space advance, to 0.01%, at most the desired value",
    inherit, WRITTEN, "0%", "ratio: the face's own U+0020 advance, unexpanded", EVALUATION,
    COMPOSITION("letter-spacing:(", "min", ")"), S(RATIO, "-2%"),
    REFUSED("-5.01%", "0.01%", "-0.001%"), "", "")
ROW("composition", "letter-spacing.desired", "The space between letters that lines aim for.",
    "a Ratio from -5% to 5% of the face's own space advance, to 0.01%, from min to max", inherit,
    WRITTEN, "0%", "ratio: the face's own U+0020 advance, unexpanded", EVALUATION,
    "\\style(basic, align:justify, letter-spacing:(min:-5%, desired:@, max:5%))\n"
    "\\document(style: basic)\n" STORY("x"),
    S(RATIO, "-1%") S(RATIO, "2.5%"), REFUSED("-5.01%", "5.01%", "0.001%"), "", "")
ROW("composition", "letter-spacing.max", "The most space between letters.",
    "a Ratio from -5% to 5% of the face's own space advance, to 0.01%, at least the desired value",
    inherit, WRITTEN, "0%", "ratio: the face's own U+0020 advance, unexpanded", EVALUATION,
    COMPOSITION("letter-spacing:(", "max", ")"), S(RATIO, "2%"),
    REFUSED("5.01%", "-0.01%", "0.001%"), "", "")
ROW("composition", "protrusion",
    "Lets punctuation hang out at the sides, so that the edges of the text look straight.",
    "a Boolean", inherit, WRITTEN, "false", "", EVALUATION, COMPOSITION("", "protrusion", ""),
    S(BOOLEAN, "true"), REFUSED("yes"), "", "")
/* A list of entries, replaced whole along the style chain; `[]` is none. Each entry's parts: */
ROW("composition", "protrusion-amounts.characters",
    "The characters that hang out by these amounts.",
    "a nonempty String: each character of it takes its entry's left and right; required", inherit,
    REQUIRED, "required", "", EVALUATION,
    COMPOSITION("protrusion-amounts:[(", "characters", ",right:70%)]"), S(STRING, "\".,\""),
    REFUSED("\"\""), "", "")
ROW("composition", "protrusion-amounts.left", "How much of the character hangs out on the left.",
    "a Ratio from 0% to 100% of the edge cluster's unexpanded advance, to 0.1%: what it hangs at "
    "a line's left edge; an entry sets left, right or both",
    inherit, DERIVED, "the face's own amount, else microtype's",
    "ratio: the edge cluster's unexpanded advance", EVALUATION,
    COMPOSITION("protrusion-amounts:[(characters:\"A\",right:0%,", "left", ")]"), S(RATIO, "50%"),
    REFUSED("100.1%", "-1%", "50.05%"), "", "")
ROW("composition", "protrusion-amounts.right", "How much of the character hangs out on the right.",
    "a Ratio from 0% to 100% of the edge cluster's unexpanded advance, to 0.1%: what it hangs at "
    "a line's right edge; an entry sets left, right or both",
    inherit, DERIVED, "the face's own amount, else microtype's",
    "ratio: the edge cluster's unexpanded advance", EVALUATION,
    COMPOSITION("protrusion-amounts:[(characters:\".\",left:0%,", "right", ")]"), S(RATIO, "100%"),
    REFUSED("100.1%", "-1%", "50.05%"), "", "")
ROW("composition", "scoring", "How lines and hyphens are weighed when the line breaks are chosen.",
    "a record of whole-number coefficients", inherit, DERIVED,
    "line-penalty 10; auto-hyphen-penalty 100 in justified text, else 5", "", EVALUATION,
    COMPOSITION("", "scoring", ""), S(RECORD, "()"), REFUSED(NULL), "", "")
#define SCORE(name, means, kind, value) \
    ROW("composition", "scoring." name, means, "a whole number from 0 to 1000000", inherit, kind, \
        value, "", EVALUATION, COMPOSITION("scoring:(", name, ")"), S(INTEGER, "10"), \
        REFUSED("1000001", "-1"), "", "")
SCORE("line-penalty", "The cost of each line: more makes paragraphs shorter.", WRITTEN, "10")
SCORE("auto-hyphen-penalty", "The cost of each hyphen: more makes hyphens rarer.", DERIVED,
      "100 in justified text, else 5")
#undef SCORE
ROW("paragraph", "tab-size", "The distance between tab stops where the paragraph sets none.",
    "a positive absolute Length: the default stops' spacing (LANGUAGE §4)", inherit, FONT,
    "four spaces of the tab's font", "", GRAPH, PARAGRAPH("tab-size"), S(LENGTH, "12pt"),
    REFUSED("0pt"), "", "number")
ROW("paragraph", "drop-cap", "How many lines the large first letters reach down.",
    "a whole number from 1 to 10: the lines the paragraph's first letters drop (LANGUAGE §4)",
    inherit, DERIVED, "no drop cap", "", GRAPH, PARAGRAPH("drop-cap"), S(INTEGER, "3"),
    REFUSED("0", "11"), "", "number")
ROW("paragraph", "drop-cap-letters", "How many letters of the first word are set large.",
    "a whole number from 1 to 8: the grapheme clusters of the first word a drop cap takes", inherit,
    WRITTEN, "1", "", GRAPH, PARAGRAPH("drop-cap-letters"), S(INTEGER, "2"), REFUSED("0", "9"), "",
    "number")
ROW("paragraph", "drop-cap-style", "The style of the large first letters.",
    "a declared style's name: the drop cap letters' font, weight, colour and features over the "
    "paragraph's text (never its size)",
    inherit, DERIVED, "the paragraph's text", "", GRAPH,
    "\\style(t,font-weight:700)\n\\style(s,drop-cap-style:@)\n" STORY("\\block(s){x}"),
    S(SYMBOL, "t"), REFUSED("1pt"), "", "style")
ROW("paragraph", "split", "Sets the paragraph in this many narrow columns side by side.",
    "none, or a whole number, 2 or more: lanes of one width side by side in the paragraph's "
    "column, filled "
    "in order to the least height (LANGUAGE §4)",
    inherit, WRITTEN, "none", "", GRAPH, PARAGRAPH("split"),
    S(NONE, "none") S(INTEGER, "2") S(INTEGER, "40"), REFUSED("1", "4294967295", "2pt"), "",
    "number")
ROW("paragraph", "split-gutter", "The space between the columns of a split paragraph.",
    "a nonnegative Length or em: the space between a split paragraph's lanes, an em of the "
    "paragraph's own font size",
    inherit, WRITTEN, "1em", "em: its own font size", GRAPH, PARAGRAPH("split-gutter"),
    S(LENGTH, "6pt") S(EM, "1em"), REFUSED("-1pt", "2"), "", "number")
ROW("paragraph's own", "marker", "The sign before a bulleted item, in place of the bullet.",
    "a String of 1 to 15 bytes: a bulleted list item's marker in place of its bullet (LANGUAGE "
    "§6)",
    never, DERIVED,
    "a bulleted item's: \"•\", \"–\" and \"•\" at nesting depths 1 to 3, then again", "", GRAPH,
    PARAGRAPH("marker"), S(STRING, "\"\xE2\x80\x93\""), REFUSED("\"\"", "\"0123456789abcdef\""), "",
    "")
ROW("paragraph", "marker-gap", "The space between an item's marker and its text.",
    "a nonnegative Length, absolute or em of the item's font size: from a list item's marker "
    "to its text, 0.5em unless set (LANGUAGE §6)",
    inherit, WRITTEN, "0.5em", "em: the item's font size", GRAPH, PARAGRAPH("marker-gap"),
    S(LENGTH, "4pt") S(EM, "0.5em"), REFUSED("-1pt", "-0.5em"), "", "number")
/* Hyphenation's word rules (LANGUAGE §6), where the paragraph hyphenates automatically. */
ROW("paragraph", "hyphenate-min-word", "The fewest letters a word must have to be hyphenated.",
    "a whole number from 1 to 32: the fewest letters a word needs to break (LANGUAGE §6)", inherit,
    WRITTEN, "1", "", GRAPH, PARAGRAPH("hyphenate-min-word"), S(INTEGER, "6"),
    REFUSED("0", "33", "6pt"), "", "number")
ROW("paragraph", "hyphenate-min-before", "The fewest letters of a word left before its hyphen.",
    "a whole number from 1 to 16: the fewest letters before an automatic hyphen (LANGUAGE §6)",
    inherit, DERIVED, "the patterns' own: en-us 2, da 2", "", GRAPH,
    PARAGRAPH("hyphenate-min-before"), S(INTEGER, "3"), REFUSED("0", "17"), "", "number")
ROW("paragraph", "hyphenate-min-after", "The fewest letters of a word carried to the next line.",
    "a whole number from 1 to 16: the fewest letters after an automatic hyphen (LANGUAGE §6)",
    inherit, DERIVED, "the patterns' own: en-us 3, da 2", "", GRAPH,
    PARAGRAPH("hyphenate-min-after"), S(INTEGER, "4"), REFUSED("0", "17"), "", "number")
ROW("paragraph", "hyphenate-limit",
    "How many lines in a row may end with a hyphen; 0 sets no limit.",
    "a whole number of zero or more: the most consecutive lines that may end in a hyphen before "
    "an automatic one is barred, 0 for no limit; an authored \\- counts and is never barred "
    "(LANGUAGE §6)",
    inherit, WRITTEN, "3", "", GRAPH, PARAGRAPH("hyphenate-limit"),
    S(INTEGER, "2") S(INTEGER, "40"), REFUSED("1.5", "-1"), "", "number")
ROW("paragraph", "hyphenate-capitalized", "Whether words that start with a capital are hyphenated.",
    "a Boolean: whether a word starting with a capital breaks (LANGUAGE §6)", inherit, WRITTEN,
    "true", "", GRAPH, PARAGRAPH("hyphenate-capitalized"), S(BOOLEAN, "false"), REFUSED("1", "no"),
    "", "")
ROW("paragraph", "hyphenate-zone",
    "Hyphenates a word only if the line would otherwise end with more space than this.",
    "a nonnegative Length or em: an automatic hyphen ends a line only where ending it before the "
    "hyphen's word would leave more than this empty, an em of the paragraph's own font size; 0pt "
    "for anywhere (LANGUAGE §6)",
    inherit, WRITTEN, "0pt", "em: its own font size", GRAPH, PARAGRAPH("hyphenate-zone"),
    S(LENGTH, "3mm") S(EM, "2em"), REFUSED("-1pt", "2"), "", "number")
ROW("paragraph", "hyphenate-across",
    "Whether the last line of a column, frame or page may end with a hyphen.",
    "a Boolean, or the Symbol spread: whether an automatic hyphen may end a column, frame or "
    "page; spread, everywhere but before a page turn (LANGUAGE §6)",
    inherit, WRITTEN, "true", "", GRAPH, PARAGRAPH("hyphenate-across"),
    S(BOOLEAN, "false") S(SYMBOL, "spread"), REFUSED("1", "page"), "spread", "")
ROW("paragraph", "span", "How many of its frame's columns the paragraph runs across.",
    "none, all, or a whole number, 2 or more: the columns of its frame the paragraph spans, the "
    "band of "
    "columns above it balanced (LANGUAGE §4)",
    inherit, WRITTEN, "none", "", GRAPH, PARAGRAPH("span"),
    S(NONE, "none") S(SYMBOL, "all") S(INTEGER, "2") S(INTEGER, "40"),
    REFUSED("1", "4294967295", "2pt"), "all", "number")
ROW("paragraph", "baseline-grid-align",
    "Stands the paragraph's lines on the document's baseline grid.",
    "a Boolean: its lines stand on the document's baseline grid (LANGUAGE §4)", inherit, WRITTEN,
    "false", "", GRAPH, PARAGRAPH("baseline-grid-align"), S(BOOLEAN, "true"), REFUSED("1", "yes"),
    "", "")
ROW("paragraph", "start-indent", "Moves every line in from the side where lines start.",
    "a nonnegative Length, absolute or in em of the paragraph's own font size; an item's or a "
    "quote's, 0.25in unless set, is added to the indent it stands in, as a contents' entries' is, "
    "0.25in for each level below the first it lists (LANGUAGE §4)",
    inherit, WRITTEN, "0pt", "em: its own font size", GRAPH, PARAGRAPH("start-indent"),
    S(LENGTH, "6pt") S(EM, "2em"), REFUSED("-1pt", "-1em"), "", "number")
ROW("paragraph", "first-indent", "Moves the first line in; a negative length moves it out.",
    "a signed Length, absolute or in em of the paragraph's own font size (its parts of one sign), "
    "added to the start indent of the paragraph's first line alone; negative hangs it, never "
    "before the start edge (LANGUAGE §4)",
    inherit, WRITTEN, "0pt", "em: its own font size", GRAPH, PARAGRAPH("first-indent"),
    S(LENGTH, "12pt") S(EM, "1em"), REFUSED("2"), "", "number")
ROW("paragraph", "end-indent", "Ends every line this far before the side where lines end.",
    "a nonnegative Length, absolute or in em of the paragraph's own font size, narrowing every "
    "line at the end edge; an item's or a quote's, for a quote 0.25in unless set, is added to the "
    "indent it stands in (LANGUAGE §4)",
    inherit, WRITTEN, "0pt", "em: its own font size", GRAPH, PARAGRAPH("end-indent"),
    S(LENGTH, "6pt") S(EM, "1em"), REFUSED("-1pt"), "", "number")
ROW("paragraph's own", "first-line-style",
    "A style for whatever text stands in the paragraph's first line.",
    "a declared style's name: its font, size, weight, italic, colour, OpenType features and "
    "tracking over the text of the paragraph's first line, as composition breaks it",
    never, DERIVED, "the paragraph's text", "", GRAPH,
    "\\style(t,caps:small)\n\\style(s,first-line-style:@)\n" STORY("\\block(s){x}"), S(SYMBOL, "t"),
    REFUSED("1pt"), "", "style")
/* The paragraph box (LANGUAGE §6): the names every box uses. */
ROW("paragraph box", "fill", "The paint behind the paragraph.",
    "a paint, as a frame's fill: a colour, a tint, a gradient or none; behind the paragraph's "
    "text, one box for adjacent paragraphs with the same box",
    never, WRITTEN, "none", "", GRAPH, PARAGRAPH("fill"),
    S(SYMBOL, "black") S(NONE, "none") S(RECORD, "(r:1,g:2,b:3)") S(COLOR, "#010203"),
    REFUSED("1pt"), "black, white, paper, registration", "colour, gradient")
ROW("paragraph box", "stroke", "The line round the paragraph, or along the edges it names.",
    "a box's line, as a frame's stroke, or a record of its edges (paragraph rules); none when "
    "omitted",
    never, WRITTEN, "none", "", GRAPH, STORY("\\block(stroke:@){x}"),
    S(SYMBOL, "black") S(COLOR, "#0a0ac8") S(NONE, "none") S(RECORD, "(paint:black,width:0.5pt)")
        S(RECORD, "(top:black)"),
    REFUSED("1pt", "(top:black,paint:black)"), "black, white, paper, registration",
    "colour, gradient, line, record")
ROW("paragraph box", "corner", "How far the corners of the paragraph's box are rounded.",
    "one radius, or a record of its corners, as a frame's; square when omitted and with edges",
    never, WRITTEN, "0pt", "", GRAPH, PARAGRAPH("corner"),
    S(LENGTH, "2pt") S(RECORD, "(top-left:2pt)"), REFUSED("-1pt", "(middle:1pt)"), "",
    "number, record")
ROW("paragraph box", "inset", "The space between the edges of the paragraph's box and its text.",
    "a nonnegative absolute Length, or a record of top, right, bottom and left merging with "
    "the default: left and right narrow and move the lines, top and bottom add space inside the "
    "box",
    never, DERIVED,
    "4pt at every edge with a fill, else at each edge the stroke draws; 0pt elsewhere", "", GRAPH,
    PARAGRAPH("inset"), S(LENGTH, "3mm") S(RECORD, "(top:2pt,left:1pt)"),
    REFUSED("-1pt", "(middle:1pt)"), "", "number, record")
ROW("paragraph box", "box-width",
    "How wide the paragraph's box is: the column, its text, or a length.",
    "the Symbol column (default) or text, or a positive absolute Length from the column's "
    "left edge; the box's width only, never the lines'",
    never, WRITTEN, "column", "", GRAPH, PARAGRAPH("box-width"),
    S(SYMBOL, "text") S(LENGTH, "30mm"), REFUSED("wide", "0pt"), "column, text", "number")
/* A flow owns its story's continuation; omitted geometry takes the language default. */
ROW("paginate, document", "width", "The width of the page.", "a positive absolute Length",
    "the document", WRITTEN, "210mm", "", GRAPH, PAGINATE("width", ""), S(LENGTH, "8in"),
    REFUSED("0in", "-1in"), "", "number")
ROW("paginate, document", "height", "The height of the page.", "a positive absolute Length",
    "the document", WRITTEN, "297mm", "", GRAPH, PAGINATE("height", ""), S(LENGTH, "9in"),
    REFUSED("0in", "-1in"), "", "number")
ROW("paginate, document, page", "size",
    "The page's paper size by name, in place of its width and height.",
    "a named paper: a3, a4, a5, a6, b5, letter, legal or tabloid", "the document", WRITTEN, "a4",
    "", GRAPH, PAGINATE("size", ""), S(SYMBOL, "a4") S(SYMBOL, "letter"), REFUSED("a7", "1in"),
    "a3, a4, a5, a6, b5, letter, legal, tabloid", "")
ROW("paginate, document, page", "margin", "The space between the edges of the page and its text.",
    "a nonnegative absolute Length for every edge, or a record of top, bottom, and left and "
    "right or inside and outside (LANGUAGE \"Inside and outside\"), the flow body can hold",
    "the document", DERIVED, "1in, or an eighth of the page's shorter side when that is less", "",
    GRAPH, PAGINATE("margin", ""), S(LENGTH, "1in") S(RECORD, "(top:1in)"), REFUSED("-1in"), "",
    "number")
ROW("paginate, document", "bleed",
    "How far paint may reach past the edges of the page, to be cut off.",
    "a nonnegative absolute Length, or a record of top, bottom, and left and right or inside and "
    "outside (LANGUAGE \"Inside and outside\"), each edge merged with the document's",
    "the document", WRITTEN, "0in", "", GRAPH, PAGINATE("bleed", ""),
    S(LENGTH, "0.125in") S(RECORD, "(outside:0.25in)"),
    REFUSED("-1in", "(spine:1in)", "(inside:1in,left:1in)"), "", "number")
ROW("paginate, document", "gutter", "The space between two columns.",
    "a nonnegative absolute Length", "the document", WRITTEN, "4mm", "", GRAPH,
    PAGINATE("gutter", "columns:2,"), S(LENGTH, "0.25in"), REFUSED("-1in"), "", "number")
ROW("paginate", "column-balance", "Ends the last columns of the text at the same height.",
    "a Boolean; false when omitted; true sets the last page's columns to an even height", "no",
    WRITTEN, "false", "", GRAPH, PAGINATE("column-balance", "columns:2,"), S(BOOLEAN, "true"),
    REFUSED("1", "yes"), "", "")
ROW("paginate", "column-rule", "A line between the columns.",
    "a line: a paint, a `\\let` line's name or a record of `paint`, `width`, `dash` and `cap`, "
    "black and 1pt where not written, or none; drawn down the middle of each gutter of each "
    "page's text "
    "area, from its top to its bottom",
    "no", WRITTEN, "none", "", GRAPH, PAGINATE("column-rule", "columns:2,"),
    S(SYMBOL, "black") S(NONE, "none") S(RECORD, "(r:180,g:70,b:40)") S(COLOR, "#b44628")
        S(RECORD, "(paint:black,width:0.5pt,dash:[2pt,1pt],cap:round)"),
    REFUSED("(join:round)", "(end:arrow)", "(width:0pt)", "1pt"),
    "black, white, paper, registration", "colour, gradient, line")
/* A text owner's footnote area (LANGUAGE "Notes"), over the document's. */
ROW("paginate", "footnote-rule", "The short line above the footnotes.",
    "none, a colour (the rule's paint) or a record of `paint` (a colour), `width` (a positive "
    "absolute Length), `length` (a positive absolute Length, or `column`, the notes' measure) and "
    "`gap` (a nonnegative absolute Length), merging by part with the document's: the rule over "
    "each column's footnote area, `gap` above its first note",
    "the document", WRITTEN, "(paint: black, width: 0.5pt, length: 30mm, gap: 4pt)", "", GRAPH,
    PAGINATE("footnote-rule", ""),
    S(NONE, "none") S(SYMBOL, "black") S(RECORD, "(r:120,g:120,b:120)") S(COLOR, "#787878")
        S(RECORD, "(paint:black,width:0.4pt,length:column,gap:3pt)"),
    REFUSED("1pt", "(width:0pt)", "(length:0pt)", "(gap:-1pt)", "(width:1em)", "(dash:[1pt])",
            "plum"),
    "black, white, paper, registration", "colour")
ROW("paginate", "footnote-space", "The space between the text and its footnotes.",
    "a nonnegative absolute Length: the space between a column's text and its footnote area",
    "the document", WRITTEN, "8pt", "", GRAPH, PAGINATE("footnote-space", ""), S(LENGTH, "12pt"),
    REFUSED("-1pt", "1em", "2"), "", "number")
ROW("story", "footnote-rule", "The short line above the footnotes.",
    "none, a colour (the rule's paint) or a record of `paint` (a colour), `width` (a positive "
    "absolute Length), `length` (a positive absolute Length, or `column`, the notes' measure) and "
    "`gap` (a nonnegative absolute Length), merging by part with the document's: the rule over "
    "each column's footnote area, `gap` above its first note",
    "the document", WRITTEN, "(paint: black, width: 0.5pt, length: 30mm, gap: 4pt)", "", GRAPH,
    "\\story(t,through:[f],footnote-rule:@){x}\n\\page(p,width:8in,height:9in){\n\\frame(f,x:0in,"
    "y:0in,width:1in,height:1in)\n}",
    S(NONE, "none") S(SYMBOL, "black") S(RECORD, "(r:120,g:120,b:120)") S(COLOR, "#787878")
        S(RECORD, "(paint:black,width:0.4pt,length:column,gap:3pt)"),
    REFUSED("1pt", "(width:0pt)", "(length:0pt)", "(gap:-1pt)", "(width:1em)", "(dash:[1pt])",
            "plum"),
    "black, white, paper, registration", "colour")
ROW("story", "footnote-space", "The space between the text and its footnotes.",
    "a nonnegative absolute Length: the space between a column's text and its footnote area",
    "the document", WRITTEN, "8pt", "", GRAPH,
    "\\story(t,through:[f],footnote-space:@){x}\n\\page(p,width:8in,height:9in){\n\\frame(f,x:0in,"
    "y:0in,width:1in,height:1in)\n}",
    S(LENGTH, "12pt"), REFUSED("-1pt", "1em", "2"), "", "number")
ROW("frame", "footnote-rule", "The short line above the footnotes.",
    "none, a colour (the rule's paint) or a record of `paint` (a colour), `width` (a positive "
    "absolute Length), `length` (a positive absolute Length, or `column`, the notes' measure) and "
    "`gap` (a nonnegative absolute Length), merging by part with the document's: the rule over "
    "each column's footnote area, `gap` above its first note",
    "the document", WRITTEN, "(paint: black, width: 0.5pt, length: 30mm, gap: 4pt)", "", GRAPH,
    "\\page(p,width:8in,height:9in){\n\\frame(x:0in,y:0in,width:1in,height:1in,footnote-rule:@){x}"
    "\n}",
    S(NONE, "none") S(SYMBOL, "black") S(RECORD, "(r:120,g:120,b:120)") S(COLOR, "#787878")
        S(RECORD, "(paint:black,width:0.4pt,length:column,gap:3pt)"),
    REFUSED("1pt", "(width:0pt)", "(length:0pt)", "(gap:-1pt)", "(width:1em)", "(dash:[1pt])",
            "plum"),
    "black, white, paper, registration", "colour")
ROW("frame", "footnote-space", "The space between the text and its footnotes.",
    "a nonnegative absolute Length: the space between a column's text and its footnote area",
    "the document", WRITTEN, "8pt", "", GRAPH,
    "\\page(p,width:8in,height:9in){\n\\frame(x:0in,y:0in,width:1in,height:1in,footnote-space:@){"
    "x}\n}",
    S(LENGTH, "12pt"), REFUSED("-1pt", "1em", "2"), "", "number")
/* The page box beyond the trim and the paper's colour (LANGUAGE §5, §7). */
ROW("document", "slug", "The room for printer's notes outside the bleed.",
    "a nonnegative absolute Length, or a record of top, bottom, and left and right or inside and "
    "outside (LANGUAGE \"Inside and outside\"): every page's slug, each edge from the trim",
    "no", WRITTEN, "0in", "", GRAPH, DOCUMENT("slug"),
    S(LENGTH, "0.5in") S(RECORD, "(bottom:0.5in)"),
    REFUSED("-1in", "(inside:1in,right:1in)", "1em"), "", "")
ROW("document", "paper-color", "The colour of the paper, shown in the editor and never printed.",
    "a colour: the paper's, which the editor's preview paints under each page and the paint "
    "`paper` stands for; output never paints it",
    "no", DERIVED, "unset: white, never painted", "", GRAPH, DOCUMENT("paper-color"),
    S(RECORD, "(r:250,g:244,b:230)") S(COLOR, "#faf4e6") S(SYMBOL, "white"), REFUSED("1in", "plum"),
    "black, white, paper, registration", "colour")
/* The baseline grid (LANGUAGE §4), document-wide. */
ROW("document", "baseline-grid",
    "The distance between the lines that text can be set on across columns.",
    "a positive absolute Length: the grid's increment, its lines from each frame's columns' top",
    "no", DERIVED, "no grid", "", GRAPH, DOCUMENT("baseline-grid"), S(LENGTH, "12pt"),
    REFUSED("0pt", "-1pt", "1em", "2"), "", "number")
ROW("document", "baseline-grid-start",
    "How far below the top of the columns the grid's first line is.",
    "a nonnegative absolute Length: the first grid line's distance below the columns' top", "no",
    WRITTEN, "0pt", "", GRAPH, DOCUMENT("baseline-grid-start"), S(LENGTH, "6pt"),
    REFUSED("-1pt", "1em", "2"), "", "number")
/* The document's hyphenation exceptions (LANGUAGE §6). */
ROW("document", "hyphenate-exceptions",
    "Words, by language, with a hyphen wherever they may be broken.",
    "a record of languages, each a String or a list of them: words with a hyphen wherever each "
    "may break "
    "and nowhere else, single hyphens between letters, each listed once (3260)",
    "no", WRITTEN, "()", "", GRAPH, DOCUMENT("hyphenate-exceptions"),
    S(RECORD, "(en-us: [\"tide-way\"])") S(RECORD, "(en-us: \"tide-way\")"),
    REFUSED("[\"tide-way\"]", "(en-us: [\"-tide\"])", "(en-us: \"-tide\")"), "", "")
/* The footnote area every text owner inherits (LANGUAGE "Notes"). */
ROW("document", "footnote-rule", "The short line above the footnotes.",
    "none, a colour (the rule's paint) or a record of `paint` (a colour), `width` (a positive "
    "absolute Length), `length` (a positive absolute Length, or `column`, the notes' measure) and "
    "`gap` (a nonnegative absolute Length), merging by part with the defaults: the rule over each "
    "column's footnote area, `gap` above its first note",
    "no", WRITTEN, "(paint: black, width: 0.5pt, length: 30mm, gap: 4pt)", "", GRAPH,
    DOCUMENT("footnote-rule"),
    S(NONE, "none") S(SYMBOL, "black") S(RECORD, "(r:120,g:120,b:120)") S(COLOR, "#787878")
        S(RECORD, "(paint:black,width:0.4pt,length:column,gap:3pt)"),
    REFUSED("1pt", "(width:0pt)", "(length:0pt)", "(gap:-1pt)", "(width:1em)", "(dash:[1pt])",
            "plum"),
    "black, white, paper, registration", "colour")
ROW("document, paginate, story, frame", "footnote-rule.paint",
    "The colour of the line above the footnotes.", "a colour or a tint", "no", WRITTEN, "black", "",
    GRAPH, DOCUMENT_PART("footnote-rule", "paint"),
    S(SYMBOL, "black") S(RECORD, "(r:0,g:0,b:0)") S(COLOR, "#000000"), REFUSED("1pt", "plum"),
    "black, white, paper, registration", "colour")
ROW("document, paginate, story, frame", "footnote-rule.width",
    "How thick the line above the footnotes is.", "a positive absolute Length", "no", WRITTEN,
    "0.5pt", "", GRAPH, DOCUMENT_PART("footnote-rule", "width"), S(LENGTH, "0.4pt"),
    REFUSED("0pt", "1em"), "", "number")
ROW("document, paginate, story, frame", "footnote-rule.length",
    "How long the line above the footnotes is.",
    "a positive absolute Length, or column, as wide as the notes", "no", WRITTEN, "30mm", "", GRAPH,
    DOCUMENT_PART("footnote-rule", "length"), S(LENGTH, "20mm") S(SYMBOL, "column"),
    REFUSED("0pt", "page"), "column", "number")
ROW("document, paginate, story, frame", "footnote-rule.gap",
    "The space between the line and the first footnote.", "a nonnegative absolute Length", "no",
    WRITTEN, "4pt", "", GRAPH, DOCUMENT_PART("footnote-rule", "gap"),
    S(LENGTH, "3pt") S(LENGTH, "0pt"), REFUSED("-1pt"), "", "number")
ROW("document", "footnote-space", "The space between the text and its footnotes.",
    "a nonnegative absolute Length: the space between a column's text and its footnote area", "no",
    WRITTEN, "8pt", "", GRAPH, DOCUMENT("footnote-space"), S(LENGTH, "12pt"),
    REFUSED("-1pt", "1em", "2"), "", "number")
/* A table's options are read when its story is realized (LANGUAGE §8). */
ROW("table", "width", "How wide the table is.",
    "a positive absolute Length, or a Ratio up to 100% of its column's measure", "no", DERIVED,
    "its column's measure", "its column's measure, for a Ratio", EVALUATION, TABLE("width"),
    S(LENGTH, "60mm") S(RATIO, "50%"), REFUSED("0mm", "150%"), "", "number")
ROW("table", "header-rows",
    "How many first rows are its header, repeated wherever the table goes on.",
    "a whole number up to its rows' count, less its footer rows", "no", WRITTEN, "0", "",
    EVALUATION, TABLE("header-rows"), S(INTEGER, "1"), REFUSED("2"), "", "number")
ROW("table", "alternate-fill", "A paint behind every second row.",
    "a paint, as a fill: the second, fourth and so on of its body rows, counted across breaks, "
    "under each row's own fill",
    "no", WRITTEN, "none", "", EVALUATION, TABLE("alternate-fill"),
    S(SYMBOL, "black") S(NONE, "none") S(RECORD, "(r:1,g:2,b:3)") S(COLOR, "#010203"),
    REFUSED("1pt"), "black, white, paper, registration", "colour, gradient")
ROW("table", "span", "How many of its frame's columns the table runs across.",
    "`none`, `all` of its frame's columns or 2 or more of them from the first, its caption with it",
    "no", WRITTEN, "none", "", EVALUATION, TABLE("span"),
    S(NONE, "none") S(SYMBOL, "all") S(INTEGER, "2") S(INTEGER, "40"), REFUSED("1", "4294967295"),
    "all", "number")
ROW("table", "x", "Paints the table further right without moving anything else.",
    "a signed absolute Length: its rows, rules, fills, cells' text and caption are painted that "
    "far right of where layout places it, which it does not change",
    "no", WRITTEN, "0in", "", EVALUATION, TABLE("x"), S(LENGTH, "-2mm"), REFUSED("1em", "10%"), "",
    "number")
ROW("table", "y", "Paints the table further down without moving anything else.",
    "a signed absolute Length: its rows, rules, fills, cells' text and caption are painted that "
    "far down from where layout places it, which it does not change",
    "no", WRITTEN, "0in", "", EVALUATION, TABLE("y"), S(LENGTH, "-2mm"), REFUSED("1em", "10%"), "",
    "number")
ROW("table", "anchor", "Where the table stands: on lines of its own.",
    "`above`, on its own lines where it is written; `inline`, `top`, `bottom`, `outside` and "
    "`inside` are not implemented",
    "no", WRITTEN, "above", "", EVALUATION, TABLE("anchor"), S(SYMBOL, "above"),
    REFUSED("top", "left"), "above", "")
ROW("table", "cell-inset", "The space between the edges of each cell and its text.",
    "a nonnegative absolute Length, or a record of `top`, `right`, `bottom`, `left` merging with "
    "the default",
    "no", WRITTEN, "(top: 2pt, right: 4pt, bottom: 2pt, left: 4pt)", "", EVALUATION,
    TABLE("cell-inset"), S(LENGTH, "2pt") S(RECORD, "(top: 1pt)"), REFUSED("-1pt", "(middle: 1pt)"),
    "", "number, record")
ROW("table", "align", "Where the table stands when it is narrower than its column.",
    "`start`, `center`, `end`, `left`, `right`, `outside` or `inside` sets where a table narrower "
    "than its column stands. The last two follow the page side (LANGUAGE \"Inside and outside\")",
    "its style, then for: \\table, then the nearest element round it that says a place", WRITTEN,
    "center", "", EVALUATION, TABLE("align"),
    S(SYMBOL, "center") S(SYMBOL, "outside") S(SYMBOL, "inside") S(SYMBOL, "left"),
    REFUSED("justify"), "start, center, end, outside, inside, left, right", "")
ROW("table", "space-before", "The space above the table, or above its caption where that leads.",
    "a nonnegative Length, absolute or in em of the table's font size; none at a column's top",
    "its style, then for: \\table", DERIVED,
    "what the space above it lacks of 6pt beside an edge that draws, else 0pt; a caption's own",
    "em: its own font size", GRAPH, TABLE("space-before"), S(LENGTH, "6pt") S(EM, "1em"),
    REFUSED("-6pt", "5"), "", "number")
ROW("table", "space-after", "The space below the table, or below its caption where that ends it.",
    "a nonnegative Length, absolute or in em of the table's font size",
    "its style, then for: \\table", DERIVED,
    "6pt beside an edge that draws, or the `space-after` in force there where that is more, else "
    "0pt; a caption's own",
    "em: its own font size", GRAPH, TABLE("space-after"), S(LENGTH, "6pt") S(EM, "1em"),
    REFUSED("-6pt", "5"), "", "number")
ROW("table", "keep-together", "Keeps the table whole in one column where one holds it.",
    "a Boolean: false lets it break where it stands; one that the next column does not hold either "
    "breaks all the same",
    "its style, then for: \\table, then the text around it", WRITTEN, "true", "", GRAPH,
    TABLE("keep-together"), S(BOOLEAN, "false"), REFUSED("1", "all"), "", "")
ROW("row", "min-height", "The least height of the row.", "a nonnegative absolute Length", "no",
    WRITTEN, "0pt", "", EVALUATION, TABLE_ROW("min-height"), S(LENGTH, "5mm"), REFUSED("-1mm"), "",
    "number")
ROW("cell", "span", "How many columns the cell covers.", "a whole number of columns from 1", "no",
    WRITTEN, "1", "", EVALUATION, CELL("span"), S(INTEGER, "1"), REFUSED("0"), "", "number")
ROW("cell", "row-span", "How many rows the cell covers.",
    "a whole number of rows from 1, its own first, within the table and within its header, body "
    "or footer rows",
    "no", WRITTEN, "1", "", EVALUATION, CELL("row-span"), S(INTEGER, "1"), REFUSED("0", "2"), "",
    "number")
ROW("cell", "vertical-align", "Whether the text stands at the cell's top, middle or foot.",
    "`top`, `center` or `bottom` within its row", "no", WRITTEN, "top", "", EVALUATION,
    CELL("vertical-align"), S(SYMBOL, "bottom"), REFUSED("middle"), "top, center, bottom", "")
ROW("cell", "rotation", "Turns the cell's text by quarter turns.",
    "an Angle of 0deg, 90deg, 180deg or 270deg, counter-clockwise; at 90deg and 270deg the cell "
    "is the widest of its lines set unbroken, and its insets, deep",
    "no", WRITTEN, "0deg", "", EVALUATION, CELL("rotation"), S(ANGLE, "180deg") S(ANGLE, "0deg"),
    REFUSED("45deg", "-90deg", "360deg"), "", "number")
ROW("figure", "anchor",
    "Where the figure stands: where written, at the column's top or foot, or in the margin.",
    "`above`, on its own lines where it is written, `top` or `bottom` of the column where its "
    "anchor line falls, with its caption, or `outside` or `inside`, a margin note beside its "
    "anchor line (LANGUAGE \"Inside and outside\") with no caption; `inline` is not implemented",
    "no", WRITTEN, "above", "", EVALUATION, FIGURE_OWN("anchor"),
    S(SYMBOL, "above") S(SYMBOL, "top") S(SYMBOL, "outside"), REFUSED("inline", "left"),
    "above, top, bottom, outside, inside", "")
ROW("figure", "span", "How many of its frame's columns the figure runs across.",
    "`none`, `all` of its frame's columns or 2 or more of them from the first, its caption with "
    "it; not "
    "on "
    "a "
    "margin note",
    "no", WRITTEN, "none", "", EVALUATION, FIGURE_OWN("span"),
    S(NONE, "none") S(SYMBOL, "all") S(INTEGER, "2") S(INTEGER, "40"), REFUSED("1", "4294967295"),
    "all", "number")
ROW("figure", "align", "Where the figure stands when it is narrower than its column.",
    "`start`, `center`, `end`, `left`, `right`, `outside` or `inside` sets where a figure narrower "
    "than its column stands. The last two follow the page side (LANGUAGE \"Inside and outside\")",
    "its style, then for: \\figure, then the nearest element round it that says a place", WRITTEN,
    "center", "", EVALUATION, FIGURE_OWN("align"),
    S(SYMBOL, "center") S(SYMBOL, "outside") S(SYMBOL, "inside") S(SYMBOL, "left"),
    REFUSED("justify"), "start, center, end, outside, inside, left, right", "")
/* A figure's picture, its \\group, is measured when its story is realized. */
ROW("figure picture", "width", "The width of the picture's box.", "a positive absolute Length",
    "no", REQUIRED, "required with `height`; neither is its picture's natural size", "", EVALUATION,
    FIGURE("width", "height:1in,"), S(LENGTH, "3in"), REFUSED("0in", "-1in"), "", "number")
ROW("figure picture", "height", "The height of the picture's box.", "a positive absolute Length",
    "no", REQUIRED, "required with `width`; neither is its picture's natural size", "", EVALUATION,
    FIGURE("height", "width:1in,"), S(LENGTH, "2in"), REFUSED("0in", "-1in"), "", "number")
ROW("figure picture", "fit", "How the picture is scaled into its box.",
    "`contain`, `cover` or `stretch`: the image fitted into the box, as a group fits its "
    "children",
    "no", DERIVED, "unfitted: the image's natural size from the box's top left", "", EVALUATION,
    FIGURE("fit", "width:1in,height:1in,"), S(SYMBOL, "contain"), REFUSED("fill", "box"),
    "contain, cover, stretch", "")
ROW("figure picture", "clip", "Hides what reaches outside the picture's box.", "`bounds`, the box",
    "no", DERIVED, "unclipped", "", EVALUATION, FIGURE("clip", "width:1in,height:1in,"),
    S(SYMBOL, "bounds"), REFUSED("box", "lens"), "bounds", "")
/* Page and frame geometry has no containing measure or font basis to resolve against. */
ROW("page", "width", "The width of the page.", "a positive absolute Length",
    "its paginate, then the document", WRITTEN, "210mm", "", GRAPH, "\\page(p,width:@,height:9in)",
    S(LENGTH, "8in"), REFUSED("0in", "-1in"), "", "number")
ROW("page", "height", "The height of the page.", "a positive absolute Length",
    "its paginate, then the document", WRITTEN, "297mm", "", GRAPH, "\\page(p,width:8in,height:@)",
    S(LENGTH, "9in"), REFUSED("0in", "-1in"), "", "number")
ROW("page", "bleed", "How far paint may reach past the edges of the page, to be cut off.",
    "a nonnegative absolute Length, or a record of top, bottom, and left and right or inside and "
    "outside (LANGUAGE \"Inside and outside\"), each edge merged with its paginate's and the "
    "document's; none on "
    "an edge shared with another page of its spread",
    "its paginate, then the document", WRITTEN, "0in", "", GRAPH,
    "\\page(p,width:8in,height:9in,bleed:@)",
    S(LENGTH, "0.125in") S(RECORD, "(top:0.125in,left:0in)"),
    REFUSED("-1in", "(outside:1in,left:1in)"), "", "number")
ROW("frame", "shape", "An outline that the text fills, in place of a rectangle.",
    "a geometry call or a declared outline's name, its text flowing inside it, in place of width "
    "and height; on a frame in a page's tree, its groups too, or in an artwork, with the inputs "
    "of "
    "the use it is drawn for",
    "no", DERIVED, "its box from x, y, width and height", "", GRAPH, FRAME("shape", "x:0in,y:0in,"),
    S(GEOMETRY, "\\ellipse(width:1in,height:1in)"),
    REFUSED("box", "1in", "\\ellipse(width:1in,height:1in,fill:black)"), "", "outline")
ROW("frame", "along", "A path that the text follows, in one line.",
    "one open or closed path, a geometry call or a declared outline's name, its text set along it "
    "in one line, in place of width and height; on a frame in a page's tree, its groups too, or "
    "in an artwork, with the inputs of the use it is drawn for",
    "no", DERIVED, "no path", "", GRAPH, FRAME("along", "x:0in,y:0in,"),
    S(GEOMETRY, "\\path{\\move(x:0in,y:0in) \\to(x:3in,y:0in)}"), REFUSED("box", "1in"), "",
    "outline")
ROW("frame", "path-side", "Which side of the path the text stands on.",
    "top or bottom: the side of its path a frame on a path sets its line, bottom reading the path "
    "backwards; top when omitted; with along",
    "no", WRITTEN, "top", "", GRAPH,
    FRAME("path-side", "x:0in,y:0in,along:\\path{\\move(x:0in,y:0in) \\to(x:3in,y:0in)},"),
    S(SYMBOL, "bottom") S(SYMBOL, "top"), REFUSED("left", "1in"), "top, bottom", "")
ROW("frame", "path-align", "Which part of the letters rests on the path.",
    "baseline, center, ascender or descender: the line of its text standing on its path, its "
    "baseline, its ascender line (the text hangs from the path), its descender line or midway "
    "between those two; baseline when omitted; with along",
    "no", WRITTEN, "baseline", "", GRAPH,
    FRAME("path-align", "x:0in,y:0in,along:\\path{\\move(x:0in,y:0in) \\to(x:3in,y:0in)},"),
    S(SYMBOL, "baseline") S(SYMBOL, "center") S(SYMBOL, "ascender") S(SYMBOL, "descender"),
    REFUSED("middle", "1in"), "baseline, center, ascender, descender", "")
ROW("frame", "path-effect", "How the letters turn as they follow the path.",
    "rainbow, skew, ribbon, stair or gravity: how each letter stands at its place, turned to its "
    "path, its verticals vertical, its horizontals horizontal, upright, or turned toward the "
    "centre of the path's bounds; rainbow when omitted; with along",
    "no", WRITTEN, "rainbow", "", GRAPH,
    FRAME("path-effect", "x:0in,y:0in,along:\\path{\\move(x:0in,y:0in) \\to(x:3in,y:0in)},"),
    S(SYMBOL, "rainbow") S(SYMBOL, "skew") S(SYMBOL, "ribbon") S(SYMBOL, "stair")
        S(SYMBOL, "gravity"),
    REFUSED("wave", "1in"), "rainbow, skew, ribbon, stair, gravity", "")
ROW("frame", "path-start", "How far along the path the text starts.",
    "a nonnegative absolute Length along its path, before path-end; zero, the path's start, "
    "when omitted; with along",
    "no", WRITTEN, "0in", "", GRAPH,
    FRAME("path-start", "x:0in,y:0in,along:\\path{\\move(x:0in,y:0in) \\to(x:3in,y:0in)},"),
    S(LENGTH, "1in") S(LENGTH, "0in"), REFUSED("-1in", "4in"), "", "number")
ROW("frame", "path-end", "How far along the path the text ends.",
    "a positive absolute Length along its path, after path-start and within its length; its "
    "length when omitted; with along",
    "no", DERIVED, "the path's length", "", GRAPH,
    FRAME("path-end", "x:0in,y:0in,along:\\path{\\move(x:0in,y:0in) \\to(x:3in,y:0in)},"),
    S(LENGTH, "2in"), REFUSED("0in", "4in"), "", "number")
ROW("frame", "wrap-ignore", "Lets the frame's text run on where an object would push it aside.",
    "a Boolean; false when omitted; true lets every wrap pass its text", "no", WRITTEN, "false", "",
    GRAPH, FRAME("wrap-ignore", "x:0in,y:0in,width:1in,height:1in,"), S(BOOLEAN, "true"),
    REFUSED("1", "yes"), "", "")
ROW("frame", "area", "Gives the frame the place and size of a part of its page, such as `margins`.",
    "page, bleed, margins, header or footer: that box of its page", "no", DERIVED,
    "its box from x, y, width and height", "", GRAPH, FRAME("area", ""),
    S(SYMBOL, "page") S(SYMBOL, "margins"), REFUSED("spine", "1in"),
    "page, margins, bleed, header, footer", "")
ROW("frame", "x", "How far right of its page's or group's left edge it stands.",
    "a signed absolute Length, in the parent's coordinates, as every object's; 0in when omitted",
    "no", WRITTEN, "0in", "", GRAPH, FRAME("x", "y:0in,width:1in,height:1in,"),
    S(LENGTH, "1in") S(LENGTH, "-1in"), REFUSED(NULL), "", "number")
ROW("frame", "y", "How far below its page's or group's top edge it stands.",
    "a signed absolute Length, in the parent's coordinates, as every object's; 0in when omitted",
    "no", WRITTEN, "0in", "", GRAPH, FRAME("y", "x:0in,width:1in,height:1in,"),
    S(LENGTH, "1in") S(LENGTH, "-1in"), REFUSED(NULL), "", "number")
ROW("frame", "width", "The width of the frame; without one it is as wide as its text.",
    "a positive absolute Length; omitted on a rectangular frame holding its own text, derived "
    "from its text (auto-size)",
    "no", DERIVED, "its text's widest line", "", GRAPH,
    "\\page(p,width:8in,height:9in){\\frame(f,x:0in,y:0in,height:1in,width:@){x}}",
    S(LENGTH, "1in"), REFUSED("0in", "-1in"), "", "number")
ROW("frame", "height", "The height of the frame; without one it grows with its text.",
    "a positive absolute Length; omitted on a rectangular frame holding its own text or ending "
    "its story's route, derived from its text (auto-size)",
    "no", DERIVED, "its text's height", "", GRAPH, FRAME("height", "x:0in,y:0in,width:1in,"),
    S(LENGTH, "1in"), REFUSED("0in", "-1in"), "", "number")
ROW("frame", "inset", "The space between the frame's edges and its text.",
    "a nonnegative absolute Length the frame can hold, or a record of top, right, bottom and left "
    "merging with its style's",
    "its object style: its `style:` chain, then `for:` styles", WRITTEN, "0in", "", GRAPH,
    FRAME("inset", "x:0in,y:0in,width:3in,height:3in,"),
    S(LENGTH, "0.1in") S(RECORD, "(top:2pt,left:1pt)"),
    REFUSED("-1in", "2in", "(middle:1pt)", "(inside:1pt)"), "", "number, record")
ROW("frame, object style", "gutter", "The space between two columns.",
    "a nonnegative absolute Length", "its object style: its `style:` chain, then `for:` styles",
    WRITTEN, "4mm", "", GRAPH, FRAME("gutter", "x:0in,y:0in,width:1in,height:1in,"),
    S(LENGTH, "0.1in"), REFUSED("-1in"), "", "number")
ROW("frame, object style", "columns", "How many columns the text runs in.",
    "a whole number, 1 or more", "its object style: its `style:` chain, then `for:` styles",
    WRITTEN, "1", "", GRAPH, FRAME("columns", "x:0in,y:0in,width:4in,height:1in,"),
    S(INTEGER, "2") S(INTEGER, "17"), REFUSED("0", "4294967295"), "", "number")
ROW("frame", "column-balance", "Ends the last columns of the text at the same height.",
    "a Boolean; false when omitted; true sets its columns to an even height when it holds its "
    "text's last line",
    "no", WRITTEN, "false", "", GRAPH,
    FRAME("column-balance", "x:0in,y:0in,width:4in,height:1in,columns:2,"), S(BOOLEAN, "true"),
    REFUSED("1", "yes"), "", "")
ROW("frame", "vertical-align",
    "Whether the text stands at the frame's top, middle or foot, or fills its height.",
    "top, center, bottom or justify: where its composed text stands in its box, its lines moved "
    "down together by the least room its columns leave (center half of it) or spread down to its "
    "foot (justify); top when omitted; not with along, and only top with shape",
    "no", WRITTEN, "top", "", GRAPH, FRAME("vertical-align", "x:0in,y:0in,width:1in,height:1in,"),
    S(SYMBOL, "top") S(SYMBOL, "center") S(SYMBOL, "bottom") S(SYMBOL, "justify"),
    REFUSED("middle", "1in"), "top, center, bottom, justify", "")
ROW("frame", "grow", "Whether a frame without a height grows down or up with its text.",
    "down or up: with no height written, `y` is its top edge (down) or its bottom edge (up) as "
    "it grows with its text; down when omitted; not with shape, along, area or height",
    "no", WRITTEN, "down", "", GRAPH, FRAME("grow", "x:0in,y:1in,width:1in,"),
    S(SYMBOL, "down") S(SYMBOL, "up"), REFUSED("left", "1in"), "down, up", "")
ROW("frame", "first-baseline", "How far below the frame's top the first line of text stands.",
    "ascent, cap-height, x-height, leading or an absolute Length of zero or more: how far below "
    "its top inset each column's first baseline stands: the body text's leading above the "
    "baseline or its line's faces' ascent, the larger, its own extra leading dropped; its "
    "face's cap height or x-height, its line's leading, or that length; ascent when "
    "omitted; not with along, and only ascent with shape",
    "no", WRITTEN, "ascent", "", GRAPH,
    FRAME("first-baseline", "x:0in,y:0in,width:1in,height:1in,"),
    S(SYMBOL, "ascent") S(SYMBOL, "cap-height") S(SYMBOL, "x-height") S(SYMBOL, "leading")
        S(LENGTH, "12pt"),
    REFUSED("middle", "-1pt"), "ascent, cap-height, x-height, leading", "number")
ROW("frame", "column-rule", "A line between the columns.",
    "a line: a paint, a `\\let` line's name or a record of `paint`, `width`, `dash` and `cap`, "
    "black and 1pt where not written, or none; drawn down the middle of each gutter, from its "
    "inset box's "
    "top to its bottom, after its own paint and before its text",
    "no", WRITTEN, "none", "", GRAPH,
    FRAME("column-rule", "x:0in,y:0in,width:4in,height:1in,columns:2,"),
    S(SYMBOL, "black") S(COLOR, "#0a0ac8") S(NONE, "none")
        S(RECORD, "(paint:(r:0,g:0,b:255),width:0.5pt)") S(RECORD, "(dash:[3pt,2pt])"),
    REFUSED("(position:inside)", "(start:arrow)", "(width:-1pt)", "1pt"),
    "black, white, paper, registration", "colour, gradient, line")
ROW("frame", "fill", "The paint behind the frame's text.",
    "a paint: a colour, a tint, a gradient or none; none when omitted; painted in its box "
    "behind its text",
    "its object style: its `style:` chain, then `for:` styles", WRITTEN, "none", "", GRAPH,
    FRAME("fill", "x:0in,y:0in,width:1in,height:1in,"),
    S(SYMBOL, "black") S(RECORD, "(r:0,g:0,b:0)") S(COLOR, "#000000") S(NONE, "none"),
    REFUSED("1pt", "(paint:black)"), "black, white, paper, registration", "colour, gradient")
ROW("frame", "stroke", "The line round the frame, or along the edges it names.",
    "a box's line, as a rectangle's: a paint, a `\\let` line's name, or a record of `paint`, "
    "`width`, `dash`, `cap`, `join` and `position`, or a record of its edges, in place or named "
    "with `\\let`; none when omitted; over its fill, behind its text",
    "its object style: its `style:` chain, then `for:` styles", WRITTEN, "none", "", GRAPH,
    FRAME("stroke", "x:0in,y:0in,width:1in,height:1in,"),
    S(SYMBOL, "black") S(COLOR, "#0a0ac8") S(NONE, "none")
        S(RECORD, "(paint:black,width:2pt,position:inside)") S(RECORD, "(top:black,bottom:black)"),
    REFUSED("1pt", "(paint:black,end:arrow)", "(top:black,paint:black)"),
    "black, white, paper, registration", "colour, gradient, line, record")
ROW("frame", "corner", "How far the frame's corners are rounded.",
    "one radius, as a rectangle's corner, or a record of its corners; square when omitted",
    "its object style: its `style:` chain, then `for:` styles", WRITTEN, "0pt", "", GRAPH,
    FRAME("corner", "x:0in,y:0in,width:1in,height:1in,"),
    S(LENGTH, "4pt") S(RECORD, "(top-left:4pt)"), REFUSED("-1pt", "(top:1pt)"), "",
    "number, record")
ROW("rectangle, ellipse", "area",
    "Gives it the place and size of a part of its page, such as `bleed`.",
    "page, bleed, margins, header or footer: that box of its page, instead of x, y, width and "
    "height",
    "no", DERIVED, "its box from x, y, width and height", "", GRAPH,
    RECTANGLE("area:@,fill:(r:0,g:0,b:0)"),
    S(SYMBOL, "page") S(SYMBOL, "bleed") S(SYMBOL, "margins"), REFUSED("spine", "1in"),
    "page, bleed, margins, header, footer", "")
ROW("rectangle, ellipse, line", "x", "How far right of its page's or group's left edge it stands.",
    "a signed absolute Length, in the parent's coordinates; 0in when omitted", "no", WRITTEN, "0in",
    "", GRAPH, RECTANGLE("y:0in,width:1in,height:1in,fill:black,x:@"), S(LENGTH, "-1in"),
    REFUSED("10%"), "", "number")
ROW("rectangle, ellipse, line", "y", "How far below its page's or group's top edge it stands.",
    "a signed absolute Length, in the parent's coordinates; 0in when omitted", "no", WRITTEN, "0in",
    "", GRAPH, RECTANGLE("x:0in,width:1in,height:1in,fill:black,y:@"), S(LENGTH, "-1in"),
    REFUSED("10%"), "", "number")
ROW("rectangle, ellipse", "width", "How wide it is.", "a positive absolute Length, with `height`",
    "no", REQUIRED, "required, with `height`, unless `area` is written", "", GRAPH,
    RECTANGLE("x:0in,y:0in,height:1in,width:@"), S(LENGTH, "1in"), REFUSED("0in", "-1in", "10%"),
    "", "number")
ROW("rectangle, ellipse", "height", "How tall it is.", "a positive absolute Length, with `width`",
    "no", REQUIRED, "required, with `width`, unless `area` is written", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:@"), S(LENGTH, "1in"), REFUSED("0in", "-1in", "10%"),
    "", "number")
ROW("rectangle, rectangle value", "corner", "How far its corners are rounded.",
    "a nonnegative absolute Length for every corner, or a record of `top-left`, `top-right`, "
    "`bottom-right` and `bottom-left`, each at most once, merging by part with zero; each radius "
    "at most half the shorter side where drawn; square when omitted; the record in place or named "
    "with `\\let`",
    "its object style: its `style:` chain, then `for:` styles", WRITTEN, "0pt", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:black,corner:@"),
    S(LENGTH, "4pt") S(LENGTH, "2in") S(RECORD, "(top-left:4pt,bottom-right:2mm)") S(RECORD, "()"),
    REFUSED("-1pt", "2", "1em", "(top:1pt)", "(top-left:1pt,top-left:2pt)"), "", "number, record")
ROW("rectangle, frame, rectangle value, object style, paragraph box, table, cell",
    "corner.top-left", "How far the top left corner is rounded.", "a nonnegative absolute Length",
    "no", WRITTEN, "0pt", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:black,corner:(top-left:@)"),
    S(LENGTH, "0pt") S(LENGTH, "3mm"), REFUSED("-1pt", "50%"), "", "number")
ROW("rectangle, frame, rectangle value, object style, paragraph box, table, cell",
    "corner.top-right", "How far the top right corner is rounded.", "a nonnegative absolute Length",
    "no", WRITTEN, "0pt", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:black,corner:(top-right:@)"),
    S(LENGTH, "0pt") S(LENGTH, "3mm"), REFUSED("-1pt", "50%"), "", "number")
ROW("rectangle, frame, rectangle value, object style, paragraph box, table, cell",
    "corner.bottom-right", "How far the bottom right corner is rounded.",
    "a nonnegative absolute Length", "no", WRITTEN, "0pt", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:black,corner:(bottom-right:@)"),
    S(LENGTH, "0pt") S(LENGTH, "3mm"), REFUSED("-1pt", "50%"), "", "number")
ROW("rectangle, frame, rectangle value, object style, paragraph box, table, cell",
    "corner.bottom-left", "How far the bottom left corner is rounded.",
    "a nonnegative absolute Length", "no", WRITTEN, "0pt", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:black,corner:(bottom-left:@)"),
    S(LENGTH, "0pt") S(LENGTH, "3mm"), REFUSED("-1pt", "50%"), "", "number")
ROW("rectangle, ellipse, path, union, intersect, subtract, declared outline", "fill",
    "The paint inside it.",
    "a paint: a colour (sRGB, CMYK, grey, Lab or a spot ink), a tint, a gradient in one colour "
    "space, or none; none when omitted",
    "its object style: its `style:` chain, then `for:` styles", WRITTEN, "none", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:@"),
    S(RECORD, "(r:0,g:0,b:0)") S(COLOR, "#000000") S(SYMBOL, "black") S(NONE, "none")
        S(RECORD, "(c:10%,m:20%,y:0%,k:5%)")
            S(RECORD, "(spot:\"Ink\",fallback:(c:0%,m:60%,y:80%,k:0%))"),
    REFUSED("1pt", "(paint:black)", "(c:1%,m:0%,y:0%)",
            "\\linear-gradient([(c:1%,m:0%,y:0%,k:0%),(r:1,g:2,b:3)])"),
    "black, white, paper, registration", "colour, gradient")
ROW("rectangle, ellipse, path, union, intersect, subtract, group, image, declared outline", "wrap",
    "How the text of nearby frames goes round it.",
    "none, bounds, outline, jump or jump-column: how text in a frame on its page goes around it; "
    "none when omitted; on a page or in an artwork, in groups too, and on a decoration, around "
    "what shows of it; outline follows a drawn shape's outline, or a group's shapes', in a page's "
    "tree under no clip or mask",
    "its object style: its `style:` chain, then `for:` styles", WRITTEN, "none", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:black,wrap:@"),
    S(SYMBOL, "bounds") S(SYMBOL, "jump-column") S(SYMBOL, "outline") S(NONE, "none"),
    REFUSED("around", "true"), "bounds, outline, jump, jump-column", "")
ROW("line, artwork's use", "wrap", "How the text of nearby frames goes round it.",
    "none, bounds, jump or jump-column: how text in a frame on its page goes around its box; none "
    "when omitted; on a page or in an artwork, in groups too, and on a decoration, around what "
    "shows of it",
    "its object style: its `style:` chain, then `for:` styles", WRITTEN, "none", "", GRAPH,
    LINE("to:(x:1in,y:1in),wrap:@"), S(SYMBOL, "bounds") S(SYMBOL, "jump-column") S(NONE, "none"),
    REFUSED("outline", "around", "true"), "bounds, jump, jump-column", "")
ROW("rectangle, ellipse, line, path, union, intersect, subtract, group, image, declared outline, "
    "artwork's use",
    "wrap-gap", "The space kept free between it and the text going round it.",
    "Insets, none below zero, by top, bottom, and left and right or inside and outside (LANGUAGE "
    "\"Inside and outside\"): the space kept around its wrap; with wrap",
    "its object style: its `style:` chain, then `for:` styles", WRITTEN, "0pt", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:black,wrap:bounds,wrap-gap:@"),
    S(LENGTH, "6pt") S(RECORD, "(top: 2pt)"), REFUSED("-1pt", "(middle: 1pt)"), "", "number")
ROW("rectangle, ellipse, line, path, union, intersect, subtract, group, image, declared outline, "
    "artwork's use",
    "wrap-side", "On which sides of it the text runs.",
    "both, largest, left, right, inside or outside (LANGUAGE \"Inside and outside\"): the side "
    "the text takes, both for text on both sides, each line running on from the left into the "
    "right; both when omitted; with wrap",
    "its object style: its `style:` chain, then `for:` styles", WRITTEN, "both", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:black,wrap:bounds,wrap-side:@"),
    S(SYMBOL, "left") S(SYMBOL, "largest"), REFUSED("middle", "outline"),
    "both, largest, left, right, inside, outside", "")
ROW("object style", "wrap", "How the text of nearby frames goes round the object.",
    "as an object's own `wrap`, read where each object is read: a drawn shape, group, image or "
    "artwork's use takes it unless it writes its own; ignored on an object that wraps nothing "
    "and on a frame",
    "named style, for: styles (the object's own option first)", WRITTEN, "none", "", GRAPH,
    "\\style(s,wrap:@)\n" RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:black,style:s"),
    S(SYMBOL, "bounds") S(SYMBOL, "jump-column") S(SYMBOL, "outline") S(NONE, "none"),
    REFUSED("around", "true"), "bounds, outline, jump, jump-column", "")
ROW("object style", "wrap-gap",
    "The space kept free between the object and the text going round it.",
    "as an object's own `wrap-gap`; ignored where the object has no wrap, its own or a style's",
    "named style, for: styles (the object's own option first)", WRITTEN, "0pt", "", GRAPH,
    "\\style(s,wrap:bounds,wrap-gap:@)\n" RECTANGLE(
        "x:0in,y:0in,width:1in,height:1in,fill:black,style:s"),
    S(LENGTH, "6pt") S(RECORD, "(top: 2pt)"), REFUSED("-1pt", "(middle: 1pt)"), "", "number")
ROW("object style", "wrap-side", "On which sides of the object the text runs.",
    "as an object's own `wrap-side`; ignored where the object has no wrap, its own or a style's",
    "named style, for: styles (the object's own option first)", WRITTEN, "both", "", GRAPH,
    "\\style(s,wrap:bounds,wrap-side:@)\n" RECTANGLE(
        "x:0in,y:0in,width:1in,height:1in,fill:black,style:s"),
    S(SYMBOL, "left") S(SYMBOL, "largest"), REFUSED("middle", "outline"),
    "both, largest, left, right, inside, outside", "")
ROW("object style", "stroke.start", "The arrowhead at a line's start.",
    "as `start` in a `\\line`'s own `stroke`; ignored on everything but a line and a path",
    "named style, for: styles (the object's own option first)", WRITTEN, "none", "", GRAPH,
    "\\style(s,stroke:(paint:black,start:@))\n" LINE("to:(x:1in,y:1in),style:s"),
    S(SYMBOL, "bar") S(NONE, "none"), REFUSED("spear"), "arrow, triangle, circle, bar", "")
ROW("object style", "stroke.end", "The arrowhead at a line's end.",
    "as `end` in a `\\line`'s own `stroke`; ignored on everything but a line and a path",
    "named style, for: styles (the object's own option first)", WRITTEN, "none", "", GRAPH,
    "\\style(s,stroke:(paint:black,end:@))\n" LINE("to:(x:1in,y:1in),style:s"),
    S(SYMBOL, "arrow") S(NONE, "none"), REFUSED("spear"), "arrow, triangle, circle, bar", "")
ROW("object style", "route", "Whether a line goes straight or with right angles.",
    "as a `\\line`'s own `route`; ignored on everything but a line",
    "named style, for: styles (the object's own option first)", WRITTEN, "straight", "", GRAPH,
    "\\style(s,route:@)\n" LINE("to:(x:1in,y:1in),style:s"), S(SYMBOL, "elbow"),
    REFUSED("curved", "true"), "straight, elbow", "")
ROW("object style", "turn-at", "How far from its start a line with right angles first turns.",
    "as a `\\line`'s own `turn-at`; ignored on everything but a line",
    "named style, for: styles (the object's own option first)", DERIVED,
    "the middle of the gap it crosses", "", GRAPH,
    "\\style(s,route:elbow,turn-at:@)\n" LINE("to:(x:1in,y:1in),style:s"), S(LENGTH, "4mm"),
    REFUSED("0pt", "20%"), "", "number")
ROW("object style", "label-at", "How far along a line its label stands.",
    "as a `\\line`'s own `label-at`; ignored on everything but a line with a label",
    "named style, for: styles (the object's own option first)", DERIVED,
    "the middle of its longest piece", "the line's length", GRAPH,
    "\\style(s,label-at:@)\n" LINE("to:(x:1in,y:1in),style:s"), S(LENGTH, "4mm") S(RATIO, "20%"),
    REFUSED("-1mm", "middle"), "", "number")
ROW("object style", "label-side", "Which side of a line its label stands on.",
    "as a `\\line`'s own `label-side`; ignored on everything but a line with a label",
    "named style, for: styles (the object's own option first)", DERIVED,
    "above a level piece, right of an upright one", "", GRAPH,
    "\\style(s,label-side:@)\n" LINE("to:(x:1in,y:1in),style:s"), S(SYMBOL, "bottom"),
    REFUSED("middle", "none"), "top, bottom, left, right, center", "")
ROW("rectangle, ellipse, path, union, intersect, subtract, declared outline", "overprint",
    "Which of its paints print over what lies under them instead of replacing it.",
    "none, fill, stroke or both: which paints print over what is under them; none when omitted",
    "its object style: its `style:` chain, then `for:` styles", WRITTEN, "none", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:black,overprint:@"),
    S(SYMBOL, "both") S(NONE, "none"), REFUSED("maybe", "true", "1"), "fill, stroke, both", "")
ROW("rectangle", "stroke", "The line round it, or along the edges it names.",
    "a line: a paint (a colour, a tint, a gradient spanning the box the line paints, or none), a "
    "`\\let` line's name, or a record of `paint`, `width`, `dash` (a positive length or a list of "
    "them, on and off; `[]` is solid), `cap`, `join` and `position`, merging by part with the "
    "default line (1pt, black, solid, butt, miter, center); the default line when omitted, none "
    "beside a fill that paints; or a record of its edges, `top`, `right`, `bottom` and `left`, "
    "each at most once and never beside a line's part, each a line, in place or named with "
    "`\\let`, running along rounded corners' arcs",
    "its object style: its `style:` chain, then `for:` styles", DERIVED,
    "the default line, 1pt black; none beside a fill that paints", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,stroke:@"),
    S(RECORD, "(r:0,g:0,b:0)") S(COLOR, "#000000") S(NONE, "none") S(SYMBOL, "black")
        S(RECORD, "(paint:black,width:0.5pt)")
            S(RECORD, "(paint:black,dash:[3pt,2pt],cap:round,join:bevel,position:inside)")
                S(RECORD, "(top:black,bottom:(paint:black,width:2pt))"),
    REFUSED("1pt", "(paint:black,end:arrow)", "(paint:black,offset:1pt)",
            "(paint:black,dash:[0pt])", "(paint:black,dash:0pt)", "(top:black,paint:black)"),
    "black, white, paper, registration", "colour, gradient, line, record")
ROW("ellipse, union, intersect, subtract", "stroke", "The line along its outline.",
    "a line, as a rectangle's: a paint, a `\\let` line's name, or a record of `paint`, `width`, "
    "`dash`, `cap`, `join` and `position`, but none of edges; the default line when omitted, none "
    "beside a fill that paints",
    "its object style: its `style:` chain, then `for:` styles", DERIVED,
    "the default line, 1pt black; none beside a fill that paints", "", GRAPH,
    "\\page(p,width:8in,height:9in){\n\\ellipse(x:0in,y:0in,width:1in,height:1in,stroke:@)\n}",
    S(RECORD, "(r:0,g:0,b:0)") S(COLOR, "#000000") S(NONE, "none") S(SYMBOL, "black")
        S(RECORD, "(paint:black,dash:[3pt,2pt],cap:round,join:bevel,position:inside)"),
    REFUSED("1pt", "(paint:black,end:arrow)", "(top:black)"), "black, white, paper, registration",
    "colour, gradient, line")
ROW("line", "stroke", "The line it is drawn with: its paint, width, dashes and ends.",
    "a line, as a rectangle's: a paint, a `\\let` line's name, or a record of `paint`, `width`, "
    "`dash`, `cap`, `join`, `start` and `end`; the default line when omitted",
    "its object style: its `style:` chain, then `for:` styles", DERIVED,
    "the default line, 1pt black", "", GRAPH, LINE("to:(x:1in,y:0in),stroke:@"),
    S(RECORD, "(r:0,g:0,b:0)") S(COLOR, "#000000") S(NONE, "none") S(SYMBOL, "black")
        S(RECORD, "(paint:black,dash:[3pt,2pt],cap:round,start:bar,end:arrow)"),
    REFUSED("1pt", "(top:black)", "(position:inside)"), "black, white, paper, registration",
    "colour, gradient, line")
ROW("path, declared outline", "stroke",
    "The line along the outline: its paint, width, dashes and ends.",
    "a line, as a rectangle's: a paint, a `\\let` line's name, or a record of `paint`, `width`, "
    "`dash`, `cap`, `join`, `start` and `end`, but none of edges, and with `position` where every "
    "part of the outline is closed; the default line when omitted, none beside a fill that paints",
    "its object style: its `style:` chain, then `for:` styles", DERIVED,
    "the default line, 1pt black; none beside a fill that paints", "", GRAPH,
    "\\page(p,width:8in,height:9in){\n\\path(stroke:@){\\to(x:1in,y:0in)\\to(x:1in,y:1in)\\close}"
    "\n}",
    S(RECORD, "(r:0,g:0,b:0)") S(COLOR, "#000000") S(NONE, "none") S(SYMBOL, "black")
        S(RECORD, "(paint:black,dash:[3pt,2pt],cap:round,position:inside)"),
    REFUSED("1pt", "(top:black)"), "black, white, paper, registration", "colour, gradient, line")
ROW("rectangle, frame, paragraph box, table, row, cell", "stroke.top",
    "The line along the top edge.",
    "a box's line: a paint (a gradient spanning what the line stroking the whole box would), a "
    "`\\let` line's name, or a record of `paint`, `width`, `dash`, `cap`, `join` and `position`, "
    "merging by part with the default line; not stroked when omitted",
    "no", WRITTEN, "none", "", GRAPH, RECTANGLE("x:0in,y:0in,width:1in,height:1in,stroke:(top:@)"),
    S(SYMBOL, "black") S(COLOR, "#0a0ac8") S(NONE, "none")
        S(RECORD, "(paint:black,width:2pt,position:inside)"),
    REFUSED("1pt", "(paint:black,end:arrow)", "(top:black)", "black,top:black"),
    "black, white, paper, registration", "colour, gradient, line")
ROW("rectangle, frame, paragraph box, table, row, cell", "stroke.right",
    "The line along the right edge.",
    "a box's line: a paint (a gradient spanning what the line stroking the whole box would), a "
    "`\\let` line's name, or a record of `paint`, `width`, `dash`, `cap`, `join` and `position`, "
    "merging by part with the default line; not stroked when omitted",
    "no", WRITTEN, "none", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,stroke:(right:@)"),
    S(SYMBOL, "black") S(COLOR, "#0a0ac8") S(NONE, "none")
        S(RECORD, "(paint:black,width:2pt,position:inside)"),
    REFUSED("1pt", "(paint:black,end:arrow)", "(top:black)", "black,right:black"),
    "black, white, paper, registration", "colour, gradient, line")
ROW("rectangle, frame, paragraph box, table, row, cell", "stroke.bottom",
    "The line along the bottom edge.",
    "a box's line: a paint (a gradient spanning what the line stroking the whole box would), a "
    "`\\let` line's name, or a record of `paint`, `width`, `dash`, `cap`, `join` and `position`, "
    "merging by part with the default line; not stroked when omitted",
    "no", WRITTEN, "none", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,stroke:(bottom:@)"),
    S(SYMBOL, "black") S(COLOR, "#0a0ac8") S(NONE, "none")
        S(RECORD, "(paint:black,width:2pt,position:inside)"),
    REFUSED("1pt", "(paint:black,end:arrow)", "(top:black)", "black,bottom:black"),
    "black, white, paper, registration", "colour, gradient, line")
ROW("rectangle, frame, paragraph box, table, row, cell", "stroke.left",
    "The line along the left edge.",
    "a box's line: a paint (a gradient spanning what the line stroking the whole box would), a "
    "`\\let` line's name, or a record of `paint`, `width`, `dash`, `cap`, `join` and `position`, "
    "merging by part with the default line; not stroked when omitted",
    "no", WRITTEN, "none", "", GRAPH, RECTANGLE("x:0in,y:0in,width:1in,height:1in,stroke:(left:@)"),
    S(SYMBOL, "black") S(COLOR, "#0a0ac8") S(NONE, "none")
        S(RECORD, "(paint:black,width:2pt,position:inside)"),
    REFUSED("1pt", "(paint:black,end:arrow)", "(top:black)", "black,left:black"),
    "black, white, paper, registration", "colour, gradient, line")
ROW("line", "from", "The object the line starts at, or a point of it, such as `box.right`.",
    "the name of an object that stands with the line, on its page, in its artwork or in its "
    "drawing: the line starts at that object's edge, on the way to its middle; or a point of its "
    "box, such as `box.left`, by the words of `content-align`; in place of `x` and `y`",
    "no", DERIVED, "the line's x and y", "", GRAPH, TIED("from:@,to:(x:1in,y:0in)"),
    S(SYMBOL, "box") S(SYMBOL, "box.top-left"), REFUSED("none", "gone", "(x:1in,y:1in)"), "*",
    "object")
ROW("line", "to.x", "How far right of the line's start its end is.",
    "a signed absolute Length, in the line's own coordinates, whose origin is its start", "no",
    REQUIRED, "required", "", GRAPH, LINE("to:(y:1in,x:@)"), S(LENGTH, "-1in"), REFUSED("10%"), "",
    "number")
ROW("line", "to.y", "How far below the line's start its end is.",
    "a signed absolute Length, in the line's own coordinates, whose origin is its start", "no",
    REQUIRED, "required", "", GRAPH, LINE("to:(x:1in,y:@)"), S(LENGTH, "-1in"), REFUSED("10%"), "",
    "number")
ROW("path", "x", "How far right the point is that the path's own points are measured from.",
    "a signed absolute Length, in the parent's coordinates: the origin of its segments; 0in when "
    "omitted",
    "no", WRITTEN, "0in", "", GRAPH, PATH("fill:black,x:@"), S(LENGTH, "-1in"), REFUSED("10%"), "",
    "number")
ROW("path", "y", "How far down the point is that the path's own points are measured from.",
    "a signed absolute Length, in the parent's coordinates: the origin of its segments; 0in when "
    "omitted",
    "no", WRITTEN, "0in", "", GRAPH, PATH("fill:black,y:@"), S(LENGTH, "-1in"), REFUSED("10%"), "",
    "number")
ROW("move, to", "x", "How far right the point is.",
    "a signed absolute Length in its path's coordinates, from -4096in to 4096in; both required",
    "no", REQUIRED, "required", "", GRAPH, SEGMENTS("\\move(y:0in,x:@)\\to(x:1in,y:1in)"),
    S(LENGTH, "-4096in"), REFUSED("4097in", "10%"), "", "number")
ROW("move, to", "y", "How far down the point is.",
    "a signed absolute Length in its path's coordinates, from -4096in to 4096in; both required",
    "no", REQUIRED, "required", "", GRAPH, SEGMENTS("\\move(x:0in,y:@)\\to(x:1in,y:1in)"),
    S(LENGTH, "-4096in"), REFUSED("4097in", "10%"), "", "number")
ROW("to", "via.x", "How far right the point is that the curve passes through.",
    "a signed absolute Length in its path's coordinates: a point the curve passes through "
    "halfway; its control point, 2 via - (start + end) / 2, stays within 4096in",
    "no", REQUIRED, "required", "", GRAPH, SEGMENTS("\\to(x:1in,y:0in,via:(y:1in,x:@))"),
    S(LENGTH, "-1in"), REFUSED("3000in", "10%"), "", "number")
ROW("to", "via.y", "How far down the point is that the curve passes through.",
    "a signed absolute Length in its path's coordinates: a point the curve passes through "
    "halfway; its control point, 2 via - (start + end) / 2, stays within 4096in",
    "no", REQUIRED, "required", "", GRAPH, SEGMENTS("\\to(x:1in,y:0in,via:(x:0.5in,y:@))"),
    S(LENGTH, "-1in"), REFUSED("3000in", "10%"), "", "number")
ROW("to", "controls.x", "How far right the point is that the curve is drawn towards.",
    "a signed absolute Length in its path's coordinates: one of the two points the curve is drawn "
    "towards",
    "no", REQUIRED, "required", "", GRAPH,
    SEGMENTS("\\to(x:1in,y:0in,controls:[(y:1in,x:@),(x:1in,y:1in)])"), S(LENGTH, "-1in"),
    REFUSED("4097in", "10%"), "", "number")
ROW("to", "controls.y", "How far down the point is that the curve is drawn towards.",
    "a signed absolute Length in its path's coordinates: one of the two points the curve is drawn "
    "towards",
    "no", REQUIRED, "required", "", GRAPH,
    SEGMENTS("\\to(x:1in,y:0in,controls:[(x:1in,y:@),(x:1in,y:1in)])"), S(LENGTH, "-1in"),
    REFUSED("4097in", "10%"), "", "number")
ROW("to", "radius.x", "Half of how wide the ellipse is that the piece runs along.",
    "a positive absolute Length, up to 4096in", "no", REQUIRED, "required", "", GRAPH,
    SEGMENTS("\\to(x:1in,y:0in,radius:(y:1in,x:@))"), S(LENGTH, "2in"), REFUSED("0in", "10%"), "",
    "number")
ROW("to", "radius.y", "Half of how tall the ellipse is that the piece runs along.",
    "a positive absolute Length, up to 4096in", "no", REQUIRED, "required", "", GRAPH,
    SEGMENTS("\\to(x:1in,y:0in,radius:(x:1in,y:@))"), S(LENGTH, "2in"), REFUSED("0in", "10%"), "",
    "number")
/* The composition model: one ordered tree of groups, images, shapes and overrides. */
ROW("group", "area", "Gives the group the place and size of a part of its page, such as `margins`.",
    "page, bleed, margins, header or footer: that box of its page as a top-level group's position "
    "and size, "
    "instead of x, y, width and height; in an artwork, one box for every page it decorates",
    "no", DERIVED, "its box from x, y, width and height", "", GRAPH, GROUP("area:@"),
    S(SYMBOL, "page") S(SYMBOL, "bleed") S(SYMBOL, "margins"), REFUSED("spine", "1in"),
    "page, bleed, margins, header, footer", "")
ROW("group", "x", "How far right of its page's or group's left edge it stands.",
    "a signed absolute Length, in the parent's coordinates; 0in when omitted", "no", WRITTEN, "0in",
    "", GRAPH, GROUP("x:@"), S(LENGTH, "-1in"), REFUSED(NULL), "", "number")
ROW("group", "y", "How far below its page's or group's top edge it stands.",
    "a signed absolute Length, in the parent's coordinates; 0in when omitted", "no", WRITTEN, "0in",
    "", GRAPH, GROUP("y:@"), S(LENGTH, "-1in"), REFUSED(NULL), "", "number")
ROW("group", "origin.x", "How far right the point is that the group turns and scales about.",
    "a signed absolute Length, in the group's local coordinates", "no", WRITTEN, "0in", "", GRAPH,
    GROUP("origin:(x:@)"), S(LENGTH, "-1in"), REFUSED(NULL), "", "number")
ROW("group", "origin.y", "How far down the point is that the group turns and scales about.",
    "a signed absolute Length, in the group's local coordinates", "no", WRITTEN, "0in", "", GRAPH,
    GROUP("origin:(y:@)"), S(LENGTH, "-1in"), REFUSED(NULL), "", "number")
ROW("group", "rotation", "Turns the group counter-clockwise.",
    "an Angle, counter-clockwise, from -360deg to 360deg", "no", WRITTEN, "0deg", "", GRAPH,
    GROUP("rotation:@"), S(ANGLE, "-360deg") S(ANGLE, "22.5deg"), REFUSED("361deg", "-360.5deg"),
    "", "number")
ROW("group", "skew", "Slants the group by an angle.",
    "an Angle below 90deg in magnitude, the vertical axis turned counter-clockwise (the "
    "horizontal shear, as InDesign's shear angle), or a record of `x` and `y` Angles, `y` turning "
    "the horizontal axis; between the group's turn and its scale",
    "no", WRITTEN, "0deg", "", GRAPH, GROUP("skew:@"),
    S(ANGLE, "20deg") S(ANGLE, "-12.5deg") S(RECORD, "(x:10deg,y:-5deg)"),
    REFUSED("90deg", "-90deg", "(x:91deg,y:0deg)", "20", "1in"), "", "number")
ROW("group", "skew.x", "How far the upright lines lean, by an angle.",
    "an Angle below 90deg in magnitude; both axes are required", "no", REQUIRED, "required", "",
    GRAPH, GROUP("skew:(y:0deg,x:@)"), S(ANGLE, "20deg") S(ANGLE, "-20deg"), REFUSED("90deg", "20"),
    "", "number")
ROW("group", "skew.y", "How far the level lines lean, by an angle.",
    "an Angle below 90deg in magnitude; both axes are required", "no", REQUIRED, "required", "",
    GRAPH, GROUP("skew:(x:0deg,y:@)"), S(ANGLE, "20deg") S(ANGLE, "-20deg"), REFUSED("90deg", "20"),
    "", "number")
ROW("group", "scale", "Makes the group larger or smaller; a negative share mirrors it.",
    "a Ratio of magnitude 1% to 10000% of local size, negative to reflect, or a record of `x` and "
    "`y`",
    "no", WRITTEN, "100%", "local size", GRAPH, GROUP("scale:@"),
    S(RATIO, "150%") S(RECORD, "(x:50%,y:200%)"), REFUSED("0%", "0.5%", "10001%"), "", "number")
ROW("group", "scale.x", "Makes the group wider or narrower.",
    "a Ratio of magnitude 1% to 10000% of local size; both axes are required", "no", REQUIRED,
    "required", "local size", GRAPH, GROUP("scale:(y:100%,x:@)"), S(RATIO, "10000%"),
    REFUSED("0%", "10001%"), "", "number")
ROW("group", "scale.y", "Makes the group taller or shorter.",
    "a Ratio of magnitude 1% to 10000% of local size; both axes are required", "no", REQUIRED,
    "required", "local size", GRAPH, GROUP("scale:(x:100%,y:@)"), S(RATIO, "10000%"),
    REFUSED("0%", "10001%"), "", "number")
ROW("group, object style", "opacity", "How far what lies beneath shows through: 100% hides it.",
    "a Ratio from 0% to 100% of the finished group",
    "its object style: its `style:` chain, then `for:` styles", WRITTEN, "100%",
    "the finished group's alpha", GRAPH, GROUP("opacity:@"), S(RATIO, "50%"),
    REFUSED("101%", "-1%"), "", "number")
ROW("group, object style", "blend", "How the group's colours mix with what lies beneath it.",
    "`normal`, `multiply`, `screen`, `overlay`, `darken`, `lighten`, `color-dodge`, `color-burn`, "
    "`hard-light`, `soft-light`, `difference`, `exclusion`, `hue`, `saturation`, `color` or "
    "`luminosity`: how the finished group composites into what lies beneath it",
    "its object style: its `style:` chain, then `for:` styles", WRITTEN, "normal", "", GRAPH,
    GROUP("blend:@"), S(SYMBOL, "multiply") S(SYMBOL, "color-dodge"),
    REFUSED("blur", "50%", "\"multiply\"", "Multiply"),
    "normal, multiply, screen, overlay, darken, lighten, color-dodge, color-burn, hard-light, "
    "soft-light, difference, exclusion, hue, saturation, color, luminosity",
    "")
ROW("group, object style", "shadow",
    "A shadow behind the group: a colour, or its paint, offset, blur and opacity.",
    "a colour (RGB, grey, CMYK, Lab or a spot), or a record of `paint` (also a gradient, spanning "
    "the effect's pixels, when blurred), `offset` (`x`, `y`), `blur` (a length, 0 for a hard edge "
    "drawn as vector) and `opacity` merged over `(paint: black, offset: (x: 1mm, y: 1mm), blur: "
    "1mm, opacity: 75%)`: drawn after the group's transform, before its opacity and blend",
    "its object style: its `style:` chain, then `for:` styles", DERIVED, "no shadow", "", GRAPH,
    GROUP("shadow:@"),
    S(SYMBOL, "black") S(RECORD, "(r:10,g:20,b:30)") S(COLOR, "#0a141e")
        S(RECORD, "(paint:black,offset:(x:2mm,y:2mm),blur:2mm,opacity:50%)")
            S(RECORD, "(c:0%,m:0%,y:0%,k:100%)") S(RECORD, "(blur:0mm)")
                S(RECORD, "(paint:(c:0%,m:0%,y:0%,k:100%),blur:0mm)"),
    REFUSED("(blur:-1mm)", "(blur:50%)", "(size:1mm)", "(opacity:120%)",
            "(paint:\\linear-gradient([black,white]),blur:0mm)"),
    "black, white, paper, registration", "colour, gradient")
ROW("group, object style", "shadow.paint", "The colour or the gradient of the shadow.",
    "a colour or a tint, or a gradient, spanning the effect's pixels, when it is blurred", "no",
    WRITTEN, "black", "", GRAPH, GROUP("shadow:(opacity:50%,paint:@)"),
    S(SYMBOL, "black") S(RECORD, "(r:0,g:0,b:0)") S(COLOR, "#000000"), REFUSED("1pt", "none"),
    "black, white, paper, registration", "colour, gradient")
ROW("group, object style", "shadow.offset", "How far the shadow falls beside the group.",
    "a record of `x` and `y`, on the page however the group is turned", "no", WRITTEN,
    "(x: 1mm, y: 1mm)", "", GRAPH, GROUP("shadow:(opacity:50%,offset:@)"),
    S(RECORD, "(x:2mm,y:-2mm)"), REFUSED("2mm", "(z:1mm)"), "", "")
ROW("group, object style", "shadow.offset.x", "How far to the right the shadow falls.",
    "a signed absolute Length", "no", WRITTEN, "0mm", "", GRAPH,
    GROUP("shadow:(offset:(y:1mm,x:@))"), S(LENGTH, "-2mm"), REFUSED("50%"), "", "number")
ROW("group, object style", "shadow.offset.y", "How far down the shadow falls.",
    "a signed absolute Length", "no", WRITTEN, "0mm", "", GRAPH,
    GROUP("shadow:(offset:(x:1mm,y:@))"), S(LENGTH, "-2mm"), REFUSED("50%"), "", "number")
ROW("group, object style", "shadow.blur",
    "How soft the edge of the shadow is; 0mm draws a hard one.", "a nonnegative absolute Length",
    "no", WRITTEN, "1mm", "", GRAPH, GROUP("shadow:(opacity:50%,blur:@)"),
    S(LENGTH, "3mm") S(LENGTH, "0mm"), REFUSED("-1mm", "50%"), "", "number")
ROW("group, object style", "shadow.opacity",
    "How strong the shadow is: 100% hides what lies beneath.", "a Ratio from 0% to 100%", "no",
    WRITTEN, "75%", "", GRAPH, GROUP("shadow:(blur:3mm,opacity:@)"), S(RATIO, "50%"),
    REFUSED("120%", "0.5"), "", "number")
ROW("group, object style", "glow",
    "A glow round the group: a colour, or its paint, blur and opacity.",
    "a colour (RGB, grey, CMYK, Lab or a spot), or a record of `paint` (also a gradient, spanning "
    "the effect's pixels, when blurred), `blur` (a length, 0 for a hard edge) and `opacity` "
    "merged over `(paint: white, blur: 2mm, opacity: 75%)`: drawn behind the group, unmoved",
    "its object style: its `style:` chain, then `for:` styles", DERIVED, "no glow", "", GRAPH,
    GROUP("glow:@"),
    S(SYMBOL, "white") S(COLOR, "#0a0ac8")
        S(RECORD, "(paint:(r:255,g:200,b:0),blur:3mm,opacity:60%)")
            S(RECORD, "(paint:(spot:\"Gold\",fallback:(c:0%,m:20%,y:90%,k:0%)),blur:2mm)")
                S(RECORD, "(paint:\\radial-gradient([white,(r:255,g:200,b:0)]),blur:2mm)"),
    REFUSED("(offset:(x:1mm,y:1mm))", "(blur:-1mm)", "(paint:black,paint:white)"),
    "black, white, paper, registration", "colour, gradient")
ROW("group, object style", "glow.paint", "The colour or the gradient of the glow.",
    "a colour or a tint, or a gradient, spanning the effect's pixels, when it is blurred", "no",
    WRITTEN, "white", "", GRAPH, GROUP("glow:(opacity:50%,paint:@)"),
    S(SYMBOL, "black") S(RECORD, "(r:0,g:0,b:0)") S(COLOR, "#000000"), REFUSED("1pt", "none"),
    "black, white, paper, registration", "colour, gradient")
ROW("group, object style", "glow.blur", "How soft the edge of the glow is; 0mm draws a hard one.",
    "a nonnegative absolute Length", "no", WRITTEN, "2mm", "", GRAPH,
    GROUP("glow:(opacity:50%,blur:@)"), S(LENGTH, "3mm") S(LENGTH, "0mm"), REFUSED("-1mm", "50%"),
    "", "number")
ROW("group, object style", "glow.opacity", "How strong the glow is: 100% hides what lies beneath.",
    "a Ratio from 0% to 100%", "no", WRITTEN, "75%", "", GRAPH, GROUP("glow:(blur:3mm,opacity:@)"),
    S(RATIO, "50%"), REFUSED("120%", "0.5"), "", "number")
ROW("group, object style", "feather", "Fades the group out along its edges.",
    "a positive absolute Length: the group drawn through a soft mask of its own coverage, opaque "
    "well inside and fading to nothing at its edge",
    "its object style: its `style:` chain, then `for:` styles", DERIVED, "no feather", "", GRAPH,
    GROUP("feather:@"), S(LENGTH, "2mm"), REFUSED("0mm", "-1mm", "50%"), "", "number")
ROW("group", "clip", "Shows only what lies inside the group's box or an outline.",
    "`bounds`, the group's box; `outline`, its children's combined outline; a geometry call, "
    "`\\ellipse(width: 1in, height: 1in)`, or a declared outline's name, in the group's "
    "coordinates after fitting",
    "no", DERIVED, "unclipped", "", GRAPH,
    "\\let(lens:\\ellipse(width:1in,height:1in))\n"
    "\\page(p,width:8in,height:9in){\n\\group(width:1in,height:1in,clip:@){"
    "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:0,g:0,b:0))}\n}",
    S(SYMBOL, "lens") S(SYMBOL, "outline") S(GEOMETRY, "\\ellipse(width:1in,height:1in)"),
    REFUSED("box", "gone", "(kind:rectangle,x:0in,y:0in,width:1in,height:1in)",
            "\\rectangle(width:0in,height:1in)", "\\ellipse(width:1in,height:1in,fill:black)"),
    "bounds, outline", "outline")
ROW("group", "width", "The width of the group's box.",
    "a positive absolute Length, with `height`: the group's box at its origin, before its "
    "transform",
    "no", REQUIRED, "required with `height`; neither is no box", "", GRAPH,
    GROUP("height:1in,width:@"), S(LENGTH, "2in"), REFUSED("0in", "-1in"), "", "number")
ROW("group", "height", "The height of the group's box.",
    "a positive absolute Length, with `width`: the group's box at its origin, before its "
    "transform",
    "no", REQUIRED, "required with `width`; neither is no box", "", GRAPH,
    GROUP("width:1in,height:@"), S(LENGTH, "2in"), REFUSED("0in", "-1in"), "", "number")
ROW("group", "fit", "How the group's content is scaled into its box.",
    "`contain`, `cover` or `stretch`, with a box: the children's bounds scaled into it", "no",
    DERIVED, "unfitted: nothing scaled", "", GRAPH, FITTED("width:2in,height:1in,fit:@"),
    S(SYMBOL, "stretch"), REFUSED("fill", "bounds"), "contain, cover, stretch", "")
ROW("group", "content-align",
    "Where the content stands in the group's box, or in each cell of an arrangement.",
    "one of nine positions, `top-left`, `top`, `top-right`, `left`, `center`, `right`, "
    "`bottom-left`, `bottom` or `bottom-right`, with `fit` or `arrange`: where the fitted bounds "
    "stand in the box, and each arranged child in its cell; `center` when omitted",
    "no", WRITTEN, "center", "", GRAPH, FITTED("width:2in,height:1in,fit:contain,content-align:@"),
    S(SYMBOL, "top-left"), REFUSED("middle", "start"),
    "top-left, top, top-right, left, center, right, bottom-left, bottom, bottom-right", "")
ROW("group", "arrange", "Places the children side by side, one below another, or in a grid.",
    "none, `row`, `column` or `grid`, first in processing order: the children one after another "
    "from (0, 0) in cells as wide as each column's widest and as tall as each row's tallest "
    "child, whatever their own x and y; none when omitted, each child at its own x and y",
    "no", WRITTEN, "none", "", GRAPH, FITTED("arrange:@"),
    S(SYMBOL, "row") S(SYMBOL, "column") S(NONE, "none"), REFUSED("stack", "free"),
    "row, column, grid", "")
ROW("group", "columns", "How many columns the grid has.",
    "a grid's columns, a whole number from 1 to 65535, instead of `rows`; a grid needs one", "no",
    REQUIRED, "required for a grid, or `rows`", "", GRAPH, FITTED("arrange:grid,columns:@"),
    S(INTEGER, "2"), REFUSED("0", "65536", "1.5", "1in"), "", "number")
ROW("group", "rows", "How many rows the grid has.",
    "a grid's rows, a whole number from 1 to 65535, instead of `columns`; filled row by row", "no",
    REQUIRED, "required for a grid, or `columns`", "", GRAPH, FITTED("arrange:grid,rows:@"),
    S(INTEGER, "3"), REFUSED("0", "65536", "-1"), "", "number")
ROW("group", "gap", "The space between arranged children.",
    "the space between arranged children, a nonnegative absolute Length, with `arrange`; zero "
    "when omitted",
    "no", WRITTEN, "0pt", "", GRAPH, FITTED("arrange:row,gap:@"), S(LENGTH, "2mm"),
    REFUSED("-1pt", "1em", "2"), "", "number")
ROW("group", "mask", "An artwork or a group that lets this group show only where it is painted.",
    "a declared artwork, or a group written in place, mask: \\group{...}, whose alpha shows "
    "what it masks",
    "no", DERIVED, "no mask", "", GRAPH, GROUP("mask:@"),
    S(SYMBOL, "emblem") S(CONTENT, "\\group{\\rectangle(width:1in,height:1in,fill:black)}"),
    REFUSED("gone"), "", "artwork, \\group")
ROW("group", "matrix[0]", "The first of the six numbers that place, turn and scale the group.",
    "a Scalar from -10000 to 10000, the first of `[a, b, c, d, e, f]`; the map must not be "
    "singular",
    "no", REQUIRED, "required: a matrix has six values", "", GRAPH,
    GROUP("matrix:[@,0,0,1,0in,0in]"), S(INTEGER, "2") S(FRACTION, "0.5"), REFUSED("0", "10001"),
    "", "number")
ROW("image", "x", "How far right of its page's or group's left edge it stands.",
    "a signed absolute Length, in the parent's coordinates; 0in when omitted", "no", WRITTEN, "0in",
    "", GRAPH, IMAGE("y:0in,width:1in,x:@"), S(LENGTH, "-1in"), REFUSED(NULL), "", "number")
ROW("image", "y", "How far below its page's or group's top edge it stands.",
    "a signed absolute Length, in the parent's coordinates; 0in when omitted", "no", WRITTEN, "0in",
    "", GRAPH, IMAGE("x:0in,width:1in,y:@"), S(LENGTH, "-1in"), REFUSED(NULL), "", "number")
ROW("image", "width", "Scales the picture to this width; its height follows.",
    "a positive absolute Length scaling the natural size in proportion; in text also a percentage "
    "above 0 and at most 100% of the measure of its text; not with `height`",
    "no", DERIVED, "its file's natural size: its pixels at their stored ppi, 72 without one", "",
    GRAPH, IMAGE("x:0in,y:0in,width:@"), S(LENGTH, "1in"), REFUSED("0in", "-1in", "1em", "50%"), "",
    "number")
ROW("image", "height", "Scales the picture to this height; its width follows.",
    "a positive absolute Length scaling the natural size in proportion; not with `width`", "no",
    DERIVED, "its file's natural size: its pixels at their stored ppi, 72 without one", "", GRAPH,
    IMAGE("x:0in,y:0in,height:@"), S(LENGTH, "1in"), REFUSED("0in", "-1in", "10%"), "", "number")
ROW("declared outline", "x", "How far right of its page's or group's left edge it stands.",
    "a signed absolute Length, in the parent's coordinates: where a declared outline is drawn, "
    "`\\lens(x:, y:, fill:)`, its own origin; 0in when omitted",
    "no", WRITTEN, "0in", "", GRAPH, OUTLINE("x:@"), S(LENGTH, "-1in"), REFUSED("10%"), "",
    "number")
ROW("declared outline", "y", "How far below its page's or group's top edge it stands.",
    "a signed absolute Length, in the parent's coordinates: where a declared outline is drawn, "
    "`\\lens(x:, y:, fill:)`, its own origin; 0in when omitted",
    "no", WRITTEN, "0in", "", GRAPH, OUTLINE("y:@"), S(LENGTH, "-1in"), REFUSED("10%"), "",
    "number")
ROW("union, intersect, subtract", "x",
    "How far right of its page's or group's left edge it stands.",
    "a signed absolute Length, in the parent's coordinates: where a boolean is drawn; 0in when "
    "omitted",
    "no", WRITTEN, "0in", "", GRAPH,
    "\\page(p,width:8in,height:9in){\n\\union(fill:black,x:@){" OPERANDS "}\n}", S(LENGTH, "-1in"),
    REFUSED("10%"), "", "number")
ROW("union, intersect, subtract", "y", "How far below its page's or group's top edge it stands.",
    "a signed absolute Length, in the parent's coordinates: where a boolean is drawn; 0in when "
    "omitted",
    "no", WRITTEN, "0in", "", GRAPH,
    "\\page(p,width:8in,height:9in){\n\\union(fill:black,y:@){" OPERANDS "}\n}", S(LENGTH, "-1in"),
    REFUSED("10%"), "", "number")
ROW("rectangle value, ellipse value, path value, boolean value", "x",
    "How far right the outline is moved.",
    "a signed absolute Length offsetting the outline in its own coordinates; 0in when omitted",
    "no", WRITTEN, "0in", "", GRAPH, GEOMETRY("\\rectangle(width:1in,height:1in,x:@)"),
    S(LENGTH, "-1in"), REFUSED("10%"), "", "number")
ROW("rectangle value, ellipse value, path value, boolean value", "y",
    "How far down the outline is moved.",
    "a signed absolute Length offsetting the outline in its own coordinates; 0in when omitted",
    "no", WRITTEN, "0in", "", GRAPH, GEOMETRY("\\rectangle(width:1in,height:1in,y:@)"),
    S(LENGTH, "-1in"), REFUSED("10%"), "", "number")
ROW("rectangle value, ellipse value", "width", "How wide the outline is.",
    "a positive absolute Length; required", "no", REQUIRED, "required", "", GRAPH,
    GEOMETRY("\\rectangle(height:1in,width:@)"), S(LENGTH, "1in"), REFUSED("0in", "-1in", "10%"),
    "", "number")
ROW("rectangle value, ellipse value", "height", "How tall the outline is.",
    "a positive absolute Length; required", "no", REQUIRED, "required", "", GRAPH,
    GEOMETRY("\\rectangle(width:1in,height:@)"), S(LENGTH, "1in"), REFUSED("0in", "-1in", "10%"),
    "", "number")
ROW("rectangle value, ellipse value, path value, boolean value", "fill",
    "An outline used as a value paints nothing; its fill is set where it is drawn.",
    "no paint: an outline paints nothing; `fill`, `stroke` and `layer` belong where it is drawn",
    "no", DERIVED, "none: an outline paints nothing", "", GRAPH,
    GEOMETRY("\\rectangle(width:1in,height:1in,fill:@)"), , REFUSED("black", "(r:0,g:0,b:0)"), "",
    "")
ROW("artwork's use", "x", "How far right of its page's or group's left edge it stands.",
    "a signed absolute Length, where one use places its artwork; 0in when omitted", "no", WRITTEN,
    "0in", "", GRAPH, USE("x:@"), S(LENGTH, "-1in"), REFUSED(NULL), "", "number")
ROW("artwork's use", "y", "How far below its page's or group's top edge it stands.",
    "a signed absolute Length, where one use places its artwork; 0in when omitted", "no", WRITTEN,
    "0in", "", GRAPH, USE("y:@"), S(LENGTH, "-1in"), REFUSED(NULL), "", "number")
ROW("artwork's use", "width", "Scales the artwork to this width; its height follows.",
    "a positive absolute Length scaling its artwork's natural size in proportion; not with "
    "`height`; on a use in text or a figure's picture too",
    "no", DERIVED, "its artwork's natural size: the far corner of what it draws, from its origin",
    "", GRAPH, USE("width:@"), S(LENGTH, "2in"), REFUSED("0in", "-1in", "1em"), "", "number")
ROW("artwork's use", "height", "Scales the artwork to this height; its width follows.",
    "a positive absolute Length scaling its artwork's natural size in proportion; not with "
    "`width`; on a use in text or a figure's picture too",
    "no", DERIVED, "its artwork's natural size: the far corner of what it draws, from its origin",
    "", GRAPH, USE("height:@"), S(LENGTH, "2in"), REFUSED("0in", "-1in", "10%"), "", "number")
/* Words of options no row above describes (LANGUAGE §3, §5, §7, §8). */
ROW("document", "binding",
    "The side the pages are bound at, which makes them left and right pages.",
    "none, left or right: the edge pages are bound at, which gives pages sides; none when "
    "omitted",
    "no", WRITTEN, "none", "", GRAPH, DOCUMENT("binding"), S(SYMBOL, "left") S(NONE, "none"),
    REFUSED("center", "inside"), "left, right", "")
ROW("document", "first-page", "Whether the first page is a right or a left one.",
    "right or left: the side of a bound document's first page; right when omitted", "no", WRITTEN,
    "right", "", GRAPH, DOCUMENT("first-page"), S(SYMBOL, "left"), REFUSED("center", "top"),
    "right, left", "")
ROW("spread", "arrange",
    "Places the pages side by side, one below another, or each at its own `x` and `y`.",
    "row, column or free: its pages side by side, one above another, or each at its own x and "
    "y; row when omitted",
    "no", WRITTEN, "row", "", GRAPH,
    "\\spread(arrange:@){\\page(width:4in,height:4in){} \\page(width:4in,height:4in){}}",
    S(SYMBOL, "free"), REFUSED("grid", "left"), "row, column, free", "")
ROW("image, group, rectangle, ellipse, line, path, artwork's use", "anchor",
    "Where an object written in text stands: in its line, above it, or in the margin.",
    "inline, above, top, bottom, outside, inside or free: where an object written in text stands "
    "(LANGUAGE \"Anchored objects\"); inline when omitted",
    "no", WRITTEN, "inline", "", EVALUATION, STORY("x\n\n\\image(\"f.png\",anchor:@)\n\ny"),
    S(SYMBOL, "outside"), REFUSED("left", "center"),
    "inline, above, top, bottom, outside, inside, free", "")
ROW("ref", "show", "What to write of the target: its label, number, title or page.",
    "label, number, title, label-title or page: what a reference shows of its target; label "
    "when omitted",
    "no", WRITTEN, "label", "", EVALUATION,
    "\\style(for:\\heading,numbering:\"{n}\")\n" STORY("\\heading(h){x}\n\n\\ref(h,show:@)"),
    S(SYMBOL, "page"), REFUSED("left", "name"), "label, number, title, label-title, page", "")
ROW("today", "format", "How the date is written, such as \"{day} {month} {year}\".",
    "a String: the date as its parts, {day}, {day:nn}, {month}, {month:nn} and {year}, with {{ "
    "and }} a brace (LANGUAGE \"\\today\"), at most 64 bytes",
    "no", DERIVED, "the long date of its text's language", "", EVALUATION,
    "\\document(date:\"2026-12-14\")\n" STORY("\\today(format:@)"), S(STRING, "\"{month} {year}\""),
    REFUSED("\"{week}\"", "\"{day\""), "", "")
ROW("list", "kind", "Whether the items have bullets or numbers.",
    "bulleted or numbered, identifying; bulleted when omitted", "no", WRITTEN, "bulleted", "",
    EVALUATION, STORY("\\list(kind:@){\\item{x}}"), S(SYMBOL, "numbered"),
    REFUSED("ordered", "left"), "bulleted, numbered", "")
ROW("space", "kind", "How wide the space is.",
    "thin, hair, em, en or digit, the subject: one explicit space of that width", "no", DERIVED,
    "a word space, U+0020", "", EVALUATION, STORY("x\\space(@)y"), S(SYMBOL, "thin"),
    REFUSED("wide", "left"), "thin, hair, em, en, digit", "")
ROW("break", "kind", "Where the next paragraph starts.",
    "column, frame, page, left or right, the subject: where the next paragraph starts (left and "
    "right with a binding)",
    "no", WRITTEN, "page", "", EVALUATION, STORY("x\n\n\\break(@)\n\ny"), S(SYMBOL, "column"),
    REFUSED("wide", "top"), "column, frame, page, left, right", "")
ROW("figure", "kind", "What it is counted and listed as, such as `plate`.",
    "any word, identifying: the kind it is counted and listed by, `\"Plate {n}\"` for plate; "
    "figure when omitted",
    "no", WRITTEN, "figure", "", EVALUATION, FIGURE_OWN("kind"), S(SYMBOL, "plate"), REFUSED(NULL),
    "*", "")
ROW("table", "row-rule", "A line between the rows.",
    "a line between body rows: a paint or a line record; none when omitted", "no", WRITTEN, "none",
    "", EVALUATION, STORY("\\table(row-rule:@){\\row{a | b}\n\\row{c | d}}"),
    S(SYMBOL, "black") S(COLOR, "#0a0ac8") S(RECORD, "(paint:black,width:1pt)") S(NONE, "none"),
    REFUSED("left"), "black, white, paper, registration", "colour, gradient, line")
ROW("table", "column-rule", "A line between the columns.",
    "a line between columns: a paint or a line record; none when omitted", "no", WRITTEN, "none",
    "", EVALUATION, STORY("\\table(column-rule:@){\\row{a | b}\n\\row{c | d}}"),
    S(SYMBOL, "black") S(COLOR, "#0a0ac8") S(RECORD, "(paint:black,width:1pt)") S(NONE, "none"),
    REFUSED("left"), "black, white, paper, registration", "colour, gradient, line")
ROW("paragraph", "tab-stops.align", "How text stands at the tab stop.",
    "start, end, center, decimal, left or right: how text stands at a tab stop written as a "
    "record; start when omitted",
    "no", WRITTEN, "start", "", GRAPH,
    "\\style(s,tab-stops:[(at:1in,align:@)])\n" STORY("\\block(s){x}"),
    S(SYMBOL, "decimal") S(SYMBOL, "right"), REFUSED("justify"),
    "start, end, center, decimal, left, right", "")
ROW("paragraph", "tab-stops.at", "How far along the line the tab stop is.",
    "a positive absolute Length, or end, the line's end; required: a stop without it is a "
    "problem at that stop",
    "no", REQUIRED, "required", "", GRAPH, "\\style(s,tab-stops:[(at:@)])\n" STORY("\\block(s){x}"),
    S(LENGTH, "1in") S(SYMBOL, "end"), REFUSED("left", "-1in"), "end", "")
/* Native command arguments. */
ROW("paragraph", "tab-stops.leader",
    "The text that is repeated up to the tab stop, such as \". \".", "a String", "no", DERIVED,
    "none", "", GRAPH, "\\style(s,tab-stops:[(at:1in,leader:@)])\n" STORY("\\block(s){x}"),
    S(STRING, "\". \""), REFUSED("1pt"), "", "")
ROW("heading", "level", "How deep the heading is: 1 for a chapter, 2 for a section, down to 6.",
    "a whole number from 1 to 6", "no", WRITTEN, "1", "", EVALUATION,
    STORY("\\heading(level:@){x}"), S(INTEGER, "2"), REFUSED("0", "7"), "", "")
ROW("heading, style", "numbering",
    "How it is numbered: a style such as `arabic` or `roman`, a format, or `none`.",
    "a counter style's name, none, or a format such as \"Chapter {n}\"",
    "its style, then for: \\heading", WRITTEN, "none", "", EVALUATION,
    STORY("\\heading(level:1,numbering:@){x}"),
    S(SYMBOL, "roman") S(NONE, "none") S(STRING, "\"Chapter {n}\""), REFUSED("greek", "\"{x}\""),
    "arabic, roman, upper-roman, alpha, upper-alpha, symbols", "")
ROW("heading", "start", "The number to go on counting from.", "a whole number, 1 or more", "no",
    DERIVED, "its counter goes on", "", EVALUATION,
    STORY("\\heading(level:1,numbering:arabic,start:@){x}"), S(INTEGER, "3"),
    REFUSED("0", "4294967296"), "", "")
ROW("heading, style", "indent-next",
    "Whether the first line of the paragraph after it keeps its indent.",
    "a Boolean: false where the paragraph directly after it takes no first indent it inherits "
    "(LANGUAGE §4); never inherited",
    "its style, then for: \\heading", WRITTEN, "false", "", EVALUATION,
    STORY("\\heading(indent-next:@){x}\n\nx"), S(BOOLEAN, "false") S(BOOLEAN, "true"),
    REFUSED("1", "none"), "", "")
ROW("block", "indent-next", "Whether the first line of the paragraph after it keeps its indent.",
    "a Boolean: false where the paragraph directly after it takes no first indent it inherits "
    "(LANGUAGE §4); never inherited",
    "its style", WRITTEN, "true", "", EVALUATION, STORY("\\block(indent-next:@){x}\n\nx"),
    S(BOOLEAN, "false") S(BOOLEAN, "true"), REFUSED("1", "none"), "", "")
ROW("align", "align", "Which side the lines keep to, or `justify` to fill the whole width.",
    "the Symbol a style's `align` takes, the subject", "no", REQUIRED, "required", "", EVALUATION,
    STORY("\\align(@){x}"),
    S(SYMBOL, "center") S(SYMBOL, "start") S(SYMBOL, "end") S(SYMBOL, "justify")
        S(SYMBOL, "center-justify") S(SYMBOL, "end-justify") S(SYMBOL, "full-justify")
            S(SYMBOL, "outside") S(SYMBOL, "inside") S(SYMBOL, "left") S(SYMBOL, "right"),
    REFUSED("middle", "2"),
    "start, justify, center, end, center-justify, end-justify, full-justify, outside, inside, "
    "left, right",
    "")
ROW("quote", "indent-next", "Whether the first line of the paragraph after it keeps its indent.",
    "a Boolean: false where the paragraph directly after it takes no first indent it inherits "
    "(LANGUAGE §4); never inherited",
    "its style, then for: \\quote", WRITTEN, "true", "", EVALUATION,
    STORY("\\quote(indent-next:@){x}\n\nx"), S(BOOLEAN, "false") S(BOOLEAN, "true"),
    REFUSED("1", "none"), "", "")
ROW("title", "indent-next", "Whether the first line of the paragraph after it keeps its indent.",
    "a Boolean: false where the paragraph directly after it takes no first indent it inherits "
    "(LANGUAGE §4); never inherited",
    "its style, then for: \\title", WRITTEN, "false", "", EVALUATION,
    STORY("\\title(indent-next:@){x}\n\nx"), S(BOOLEAN, "false") S(BOOLEAN, "true"),
    REFUSED("1", "none"), "", "")
ROW("author", "indent-next", "Whether the first line of the paragraph after it keeps its indent.",
    "a Boolean: false where the paragraph directly after it takes no first indent it inherits "
    "(LANGUAGE §4); never inherited",
    "its style, then for: \\author", WRITTEN, "false", "", EVALUATION,
    STORY("\\author(indent-next:@){x}\n\nx"), S(BOOLEAN, "false") S(BOOLEAN, "true"),
    REFUSED("1", "none"), "", "")
ROW("list", "indent-next", "Whether the first line of the paragraph after it keeps its indent.",
    "a Boolean: false where the paragraph directly after it takes no first indent it inherits "
    "(LANGUAGE §4); never inherited",
    "its style, then for: \\list", WRITTEN, "true", "", EVALUATION,
    STORY("\\list(indent-next:@){\\item{x}}\n\nx"), S(BOOLEAN, "false") S(BOOLEAN, "true"),
    REFUSED("1", "none"), "", "")
ROW("figure", "indent-next", "Whether the first line of the paragraph after it keeps its indent.",
    "a Boolean: false where the paragraph directly after it takes no first indent it inherits "
    "(LANGUAGE §4); never inherited",
    "its style, then for: \\figure", WRITTEN, "true", "", EVALUATION,
    STORY("\\figure(indent-next:@){\\group(width:1in,height:1in){\\image(\"f.png\")}}\n\nx"),
    S(BOOLEAN, "false") S(BOOLEAN, "true"), REFUSED("1", "none"), "", "")
ROW("table", "indent-next", "Whether the first line of the paragraph after it keeps its indent.",
    "a Boolean: false where the paragraph directly after it takes no first indent it inherits "
    "(LANGUAGE §4); never inherited",
    "its style, then for: \\table", WRITTEN, "true", "", EVALUATION,
    STORY("\\table(indent-next:@){\\row{a | b}}\n\nx"), S(BOOLEAN, "false") S(BOOLEAN, "true"),
    REFUSED("1", "none"), "", "")
ROW("equation", "indent-next", "Whether the first line of the paragraph after it keeps its indent.",
    "a Boolean: false where the paragraph directly after it takes no first indent it inherits "
    "(LANGUAGE §4); never inherited",
    "its style, then for: \\equation", WRITTEN, "true", "", EVALUATION,
    STORY("\\equation(indent-next:@){a}\n\nx"), S(BOOLEAN, "false") S(BOOLEAN, "true"),
    REFUSED("1", "none"), "", "")
ROW("verbatim", "indent-next", "Whether the first line of the paragraph after it keeps its indent.",
    "a Boolean: false where the paragraph directly after it takes no first indent it inherits "
    "(LANGUAGE §4); never inherited",
    "its style, then for: \\verbatim", WRITTEN, "true", "", EVALUATION,
    STORY("\\verbatim(indent-next:@){x}\n\nx"), S(BOOLEAN, "false") S(BOOLEAN, "true"),
    REFUSED("1", "none"), "", "")
ROW("contents", "indent-next", "Whether the first line of the paragraph after it keeps its indent.",
    "a Boolean: false where the paragraph directly after it takes no first indent it inherits "
    "(LANGUAGE §4); never inherited",
    "its style, then for: \\contents", WRITTEN, "true", "", EVALUATION,
    STORY("\\contents(indent-next:@)\n\nx"), S(BOOLEAN, "false") S(BOOLEAN, "true"),
    REFUSED("1", "none"), "", "")
ROW("list", "numbering",
    "How it is numbered: a style such as `arabic` or `roman`, a format, or `none`.",
    "a counter style's name, none, or a format such as \"{p}{n}.\"",
    "its style, then for: \\list(kind: numbered)", DERIVED,
    "\"{n}.\", \"({n:a})\" and \"{n:i}.\" at nesting depths 1 to 3, then again", "", EVALUATION,
    STORY("\\list(kind:numbered,numbering:@){\\item{a}}"),
    S(SYMBOL, "roman") S(NONE, "none") S(STRING, "\"{p}{n}.\""), REFUSED("greek", "\"{x}\""),
    "arabic, roman, upper-roman, alpha, upper-alpha, symbols", "")
ROW("list", "start", "The number to go on counting from.", "a whole number, 1 or more", "no",
    WRITTEN, "1", "", EVALUATION, STORY("\\list(kind:numbered,start:@){\\item{a}}"),
    S(INTEGER, "3"), REFUSED("0", "4294967296"), "", "")
ROW("figure", "numbering",
    "How it is numbered: a style such as `arabic` or `roman`, a format, or `none`.",
    "a counter style's name, none, or a format such as \"Plate {n}\"",
    "its style, then for: \\figure", WRITTEN, "arabic", "", EVALUATION,
    STORY("\\figure(numbering:@){\\rectangle(width:1in,height:1in,fill:black)}"),
    S(SYMBOL, "roman") S(NONE, "none") S(STRING, "\"Plate {n}\""), REFUSED("greek", "\"{x}\""),
    "arabic, roman, upper-roman, alpha, upper-alpha, symbols", "")
ROW("figure", "start", "The number to go on counting from.", "a whole number, 1 or more", "no",
    DERIVED, "its counter goes on", "", EVALUATION,
    STORY("\\figure(start:@){\\rectangle(width:1in,height:1in,fill:black)}"), S(INTEGER, "3"),
    REFUSED("0", "4294967296"), "", "")
ROW("table", "numbering",
    "How it is numbered: a style such as `arabic` or `roman`, a format, or `none`.",
    "a counter style's name, none, or a format such as \"Table {n}\"",
    "its style, then for: \\table", WRITTEN, "arabic", "", EVALUATION,
    STORY("\\table(numbering:@){\\row{a}}"),
    S(SYMBOL, "roman") S(NONE, "none") S(STRING, "\"Table {n}\""), REFUSED("greek", "\"{x}\""),
    "arabic, roman, upper-roman, alpha, upper-alpha, symbols", "")
ROW("table", "start", "The number to go on counting from.", "a whole number, 1 or more", "no",
    DERIVED, "its counter goes on", "", EVALUATION, STORY("\\table(start:@){\\row{a}}"),
    S(INTEGER, "3"), REFUSED("0", "4294967296"), "", "")
ROW("equation", "numbering",
    "How it is numbered: a style such as `arabic` or `roman`, a format, or `none`.",
    "a counter style's name, none, or a format such as \"({n})\"",
    "its style, then for: \\equation", WRITTEN, "none", "", EVALUATION,
    STORY("\\equation(numbering:@){a}"), S(SYMBOL, "roman") S(NONE, "none") S(STRING, "\"({n})\""),
    REFUSED("greek", "\"{x}\""), "arabic, roman, upper-roman, alpha, upper-alpha, symbols", "")
ROW("equation", "start", "The number to go on counting from.", "a whole number, 1 or more", "no",
    DERIVED, "its counter goes on", "", EVALUATION,
    STORY("\\equation(numbering:arabic,start:@){a}"), S(INTEGER, "3"), REFUSED("0", "4294967296"),
    "", "")
ROW("footnote", "numbering",
    "How it is numbered: a style such as `arabic` or `roman`, or a format.",
    "a counter style's name or a format such as \"[{n}]\": a footnote is always numbered",
    "its style, then for: \\footnote", WRITTEN, "arabic", "", EVALUATION,
    STORY("A\\footnote(numbering:@){x}"), S(SYMBOL, "roman") S(STRING, "\"[{n}]\""),
    REFUSED("greek", "\"{x}\""), "arabic, roman, upper-roman, alpha, upper-alpha, symbols", "")
ROW("footnote", "start", "The number to go on counting from.", "a whole number, 1 or more", "no",
    DERIVED, "its counter goes on", "", EVALUATION, STORY("A\\footnote(start:@){x}"),
    S(INTEGER, "3"), REFUSED("0", "4294967296"), "", "")
ROW("footnote, style", "mark-style", "The style of the note's number where it stands in the text.",
    "a declared style's name", "its style, then for: \\footnote", INHERITED,
    "the text's own, raised", "", EVALUATION,
    "\\style(m,italic:true)\n" STORY("A\\footnote(mark-style:@){x}"), S(SYMBOL, "m"),
    REFUSED("nope"), "", "style")
ROW("endnote", "numbering",
    "How it is numbered: a style such as `arabic` or `roman`, a format, or `none`.",
    "a counter style's name, none, or a format such as \"[{n}]\"", "its style, then for: \\endnote",
    WRITTEN, "arabic", "", EVALUATION, STORY("A\\endnote(numbering:@){x}\n\n\\endnotes\n"),
    S(SYMBOL, "symbols") S(NONE, "none") S(STRING, "\"[{n}]\""), REFUSED("greek", "\"{x}\""),
    "arabic, roman, upper-roman, alpha, upper-alpha, symbols", "")
ROW("endnote", "start", "The number to go on counting from.", "a whole number, 1 or more", "no",
    DERIVED, "its counter goes on", "", EVALUATION, STORY("A\\endnote(start:@){x}\n\n\\endnotes\n"),
    S(INTEGER, "3"), REFUSED("0", "4294967296"), "", "")
ROW("endnote", "mark-style", "The style of the note's number where it stands in the text.",
    "a declared style's name", "its style, then for: \\endnote", INHERITED,
    "the text's own, raised", "", EVALUATION,
    "\\style(m,italic:true)\n" STORY("A\\endnote(mark-style:@){x}\n\n\\endnotes\n"), S(SYMBOL, "m"),
    REFUSED("nope"), "", "style")
ROW("heading, style", "label-style", "The style of its number or label.", "a declared style's name",
    "its style, then for: \\heading", INHERITED, "its element's own style", "", EVALUATION,
    "\\style(m,italic:true)\n" STORY("\\heading(numbering:arabic,label-style:@){x}"),
    S(SYMBOL, "m"), REFUSED("nope"), "", "style")
ROW("list", "label-style", "The style of its number or label.", "a declared style's name",
    "its style, then for: \\list(kind: numbered)", INHERITED, "its element's own style", "",
    EVALUATION, "\\style(m,italic:true)\n" STORY("\\list(kind:numbered,label-style:@){\\item{a}}"),
    S(SYMBOL, "m"), REFUSED("nope"), "", "style")
ROW("figure", "label-style", "The style of its number or label.", "a declared style's name",
    "its style, then for: \\figure", INHERITED, "its element's own style", "", EVALUATION,
    "\\style(m,italic:true)\n" STORY(
        "\\figure(label-style:@){\\rectangle(width:1in,height:1in,fill:black)\\caption{c}}"),
    S(SYMBOL, "m"), REFUSED("nope"), "", "style")
ROW("table", "label-style", "The style of its number or label.", "a declared style's name",
    "its style, then for: \\table", INHERITED, "its element's own style", "", EVALUATION,
    "\\style(m,italic:true)\n" STORY("\\table(label-style:@){\\row{a}\\caption{c}}"),
    S(SYMBOL, "m"), REFUSED("nope"), "", "style")
ROW("caption, style", "label-separator", "What stands between the caption's label and its text.",
    "a String of at most 15 bytes with no control character: the text between its label and "
    "its text, as \": \"",
    "its style, then for: \\caption", WRITTEN, "\". \"", "", EVALUATION,
    STORY("\\figure{\\rectangle(width:1in,height:1in,fill:black)\\caption(label-separator:@){c}}"),
    S(STRING, "\": \"") S(STRING, "\"\""), REFUSED("\"0123456789abcdef\"", "colon", "3"), "", "")
ROW("equation", "label-style", "The style of its number or label.", "a declared style's name",
    "its style, then for: \\equation", INHERITED, "its element's own style", "", EVALUATION,
    "\\style(m,italic:true)\n" STORY("\\equation(numbering:arabic,label-style:@){a}"),
    S(SYMBOL, "m"), REFUSED("nope"), "", "style")
ROW("footnote", "label-style", "The style of its number or label.", "a declared style's name",
    "its style, then for: \\footnote", INHERITED, "its element's own style", "", EVALUATION,
    "\\style(m,italic:true)\n" STORY("A\\footnote(label-style:@){x}"), S(SYMBOL, "m"),
    REFUSED("nope"), "", "style")
ROW("endnote", "label-style", "The style of its number or label.", "a declared style's name",
    "its style, then for: \\endnote", INHERITED, "its element's own style", "", EVALUATION,
    "\\style(m,italic:true)\n" STORY("A\\endnote(label-style:@){x}\n\n\\endnotes\n"),
    S(SYMBOL, "m"), REFUSED("nope"), "", "style")
ROW("heading, item, equation, figure, table, footnote, endnote, frame, paginate, page, story, "
    "rectangle, ellipse, path, group, union, intersect, subtract",
    "id", "A name for it, by which the rest of the document refers to it.", "a Symbol, the subject",
    "no", DERIVED, "no id", "", EVALUATION, STORY("\\heading(@,level:1){x}"), S(SYMBOL, "intro"),
    REFUSED(NULL), "*", "")
ROW("image, artwork's use, declared outline", "id",
    "A name for it, by which the rest of the document refers to it.",
    "a Symbol, on an object of a page's, an artwork's or a group's body", "no", DERIVED, "no id",
    "", GRAPH,
    "\\artwork(tag){\\rectangle(x:0in,y:0in,width:1in,height:1in)}\n\\page(p,width:4in,height:4in){"
    "\\tag(x:0in,y:0in,id:@)}\n",
    S(SYMBOL, "boat"), REFUSED("1", "\"boat\""), "*", "")
ROW("heading, quote, title, author, list, item, link, verb, verbatim, equation, figure, caption, "
    "table, row, cell, contents, footnote, endnote, format, block",
    "style", "A style to start from; the options written here go before it.",
    "a declared style's name", "no", DERIVED, "its `for:` styles", "", EVALUATION,
    "\\style(s,italic:true)\n" STORY("\\heading(style:@){x}"), S(SYMBOL, "s"), REFUSED("t", "1"),
    "", "style")
/* The parts of a line (LANGUAGE §5); each option of one takes its own of them (value_matrix.c). */
ROW("a line", "paint", "The colour or the gradient the line is drawn in.",
    "a colour, a tint or a gradient, or none", "no", DERIVED,
    "black; the text's colour for a line of text", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,stroke:(width:2pt,paint:@)"),
    S(SYMBOL, "black") S(RECORD, "(r:0,g:0,b:0)") S(COLOR, "#000000") S(NONE, "none"),
    REFUSED("1pt", "plum"), "black, white, paper, registration", "colour, gradient")
ROW("a line", "width", "How thick the line is.",
    "a positive absolute Length; a line of text's and `text-stroke`'s in em of the text's size too",
    "no", DERIVED, "1pt; the font's own for a line of text", "", GRAPH,
    LINE("to:(x:1in,y:0in),stroke:(paint:black,width:@)"), S(LENGTH, "1pt"),
    REFUSED("0pt", "-1pt", "1em"), "", "number")
ROW("a line", "dash", "How long its dashes and the gaps between them are.",
    "a positive absolute Length, or a list of them, dash and gap in turn; `[]` is a whole line",
    "no", WRITTEN, "[]", "", GRAPH, LINE("to:(x:1in,y:0in),stroke:(paint:black,dash:@)"),
    S(LENGTH, "2pt") S(LIST, "[3pt,2pt]"), REFUSED("0pt", "[0pt]", "[3pt,-1pt]"), "",
    "number, list")
ROW("a line", "cap", "How the ends of the line look.", "butt, round or square", "no", WRITTEN,
    "butt", "", GRAPH, RECTANGLE("x:0in,y:0in,width:1in,height:1in,stroke:(paint:black,cap:@)"),
    S(SYMBOL, "round"), REFUSED("pointy"), "butt, round, square", "")
ROW("a line", "join", "How the corners of the line look.", "miter (limit 4), round or bevel", "no",
    WRITTEN, "miter", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,stroke:(paint:black,join:@)"), S(SYMBOL, "bevel"),
    REFUSED("sharp"), "miter, round, bevel", "")
ROW("a line", "position", "Whether the line lies inside, outside or on the outline.",
    "inside, center or outside: inside or outside an outline whose every part is closed, outside "
    "a path's only when it is filled",
    "no", WRITTEN, "center", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,stroke:(paint:black,position:@)"),
    S(SYMBOL, "outside") S(SYMBOL, "inside"), REFUSED("middle"), "center, inside, outside", "")
ROW("a line", "start", "The arrowhead at the line's start.",
    "none, arrow, triangle, circle or bar, as `end`, at its start", "no", WRITTEN, "none", "",
    GRAPH, LINE("to:(x:1in,y:0in),stroke:(paint:black,start:@)"), S(SYMBOL, "bar") S(NONE, "none"),
    REFUSED("spear"), "arrow, triangle, circle, bar", "")
ROW("a line", "end", "The arrowhead at the line's end.",
    "none, arrow, triangle, circle or bar: an arrowhead filled in the line's paint, sized from "
    "its width; on a path, at its open ends",
    "no", WRITTEN, "none", "", GRAPH, LINE("to:(x:1in,y:0in),stroke:(paint:black,end:@)"),
    S(SYMBOL, "arrow") S(NONE, "none"), REFUSED("spear"), "arrow, triangle, circle, bar", "")
ROW("a line", "offset",
    "How far below the baseline the line's middle is; a negative length puts it above.",
    "a signed Length, in em of the text's size too", "no", DERIVED, "where the font has that line",
    "", EVALUATION, STORY("\\format(underline:(width:1pt,offset:@)){x}"),
    S(LENGTH, "2pt") S(LENGTH, "-9pt") S(EM, "0.2em"), REFUSED("50%"), "", "number")
ROW("a line", "skip", "Whether the line is cut where it would cross the letters.",
    "a Boolean: cut round each glyph's ink it crosses, or `false`, whole", "no", WRITTEN, "true",
    "", EVALUATION, STORY("\\format(underline:(width:1pt,skip:@)){x}"), S(BOOLEAN, "false"),
    REFUSED("yes"), "", "")
/* The edges of a page or a box, wherever each may have a length of its own. */
ROW("an edge", "top", "The length at the top edge.", "a nonnegative absolute Length", "no", DERIVED,
    "what the option is there when it is left out", "", GRAPH, "\\paginate(body,margin:(top:@)){x}",
    S(LENGTH, "1in"), REFUSED("-1in", "50%"), "", "number")
ROW("an edge", "right", "The length at the right edge.", "a nonnegative absolute Length", "no",
    DERIVED, "what the option is there when it is left out", "", GRAPH,
    "\\paginate(body,margin:(right:@)){x}", S(LENGTH, "1in"), REFUSED("-1in", "50%"), "", "number")
ROW("an edge", "bottom", "The length at the bottom edge.", "a nonnegative absolute Length", "no",
    DERIVED, "what the option is there when it is left out", "", GRAPH,
    "\\paginate(body,margin:(bottom:@)){x}", S(LENGTH, "1in"), REFUSED("-1in", "50%"), "", "number")
ROW("an edge", "left", "The length at the left edge.", "a nonnegative absolute Length", "no",
    DERIVED, "what the option is there when it is left out", "", GRAPH,
    "\\paginate(body,margin:(left:@)){x}", S(LENGTH, "1in"), REFUSED("-1in", "50%"), "", "number")
ROW("an edge", "inside", "The length at the edge towards the spine.",
    "a nonnegative absolute Length, instead of `left` or `right` (LANGUAGE \"Inside and outside\")",
    "no", DERIVED, "what the option is there when it is left out", "", GRAPH,
    "\\paginate(body,margin:(inside:@)){x}", S(LENGTH, "1in"), REFUSED("-1in", "50%"), "", "number")
ROW("an edge", "outside", "The length at the edge away from the spine.",
    "a nonnegative absolute Length, instead of `left` or `right` (LANGUAGE \"Inside and outside\")",
    "no", DERIVED, "what the option is there when it is left out", "", GRAPH,
    "\\paginate(body,margin:(outside:@)){x}", S(LENGTH, "1in"), REFUSED("-1in", "50%"), "",
    "number")
/* A colour's parts, wherever one is written (LANGUAGE §3). */
ROW("color, tint, a colour", "r", "How much red, from 0 to 255.",
    "a whole number from 0 to 255, with `g` and `b`", "no", REQUIRED, "required", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:(r:@,g:0,b:0)"), S(INTEGER, "255"),
    REFUSED("256", "-1"), "", "number")
ROW("color, tint, a colour", "g", "How much green, from 0 to 255.",
    "a whole number from 0 to 255, with `r` and `b`", "no", REQUIRED, "required", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:(r:0,g:@,b:0)"), S(INTEGER, "255"),
    REFUSED("256", "-1"), "", "number")
ROW("color, tint, a colour", "b",
    "How much blue, from 0 to 255; with `l` and `a`, from blue (negative) to yellow (positive).",
    "a whole number from 0 to 255, with `r` and `g`; or a number from -128 to 127, with `l` and "
    "`a`",
    "no", REQUIRED, "required", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:(r:0,g:0,b:@)"), S(INTEGER, "255"),
    REFUSED("256", "-1"), "", "number")
ROW("color, tint, a colour", "c", "How much cyan ink.",
    "a share from 0% to 100% in whole hundredths of a percent, a finer one refused, with `m`, `y` "
    "and `k`",
    "no", REQUIRED, "required", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:(c:@,m:0%,y:0%,k:0%)"),
    S(RATIO, "40%") S(RATIO, "12.34%"), REFUSED("120%", "-1%", "0.5", "12.345%"), "", "number")
ROW("color, tint, a colour", "m", "How much magenta ink.",
    "a share from 0% to 100% in whole hundredths of a percent, a finer one refused, with `c`, `y` "
    "and `k`",
    "no", REQUIRED, "required", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:(m:@,c:0%,y:0%,k:0%)"),
    S(RATIO, "40%") S(RATIO, "12.34%"), REFUSED("120%", "-1%", "0.5", "12.345%"), "", "number")
ROW("color, tint, a colour", "y", "How much yellow ink.",
    "a share from 0% to 100% in whole hundredths of a percent, a finer one refused, with `c`, `m` "
    "and `k`",
    "no", REQUIRED, "required", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:(y:@,c:0%,m:0%,k:0%)"),
    S(RATIO, "40%") S(RATIO, "12.34%"), REFUSED("120%", "-1%", "0.5", "12.345%"), "", "number")
ROW("color, tint, a colour", "k", "How much black ink.",
    "a share from 0% to 100% in whole hundredths of a percent, a finer one refused, with `c`, `m` "
    "and `y`",
    "no", REQUIRED, "required", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:(k:@,c:0%,m:0%,y:0%)"),
    S(RATIO, "40%") S(RATIO, "12.34%"), REFUSED("120%", "-1%", "0.5", "12.345%"), "", "number")
ROW("color, tint, a colour", "gray", "How dark a grey, from 0% (white) to 100% (black).",
    "a share from 0% to 100% in whole hundredths of a percent, a finer one refused: how dark a "
    "grey, alone",
    "no", REQUIRED, "required", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:(gray:@)"), S(RATIO, "40%"),
    REFUSED("120%", "-1%", "0.5", "12.345%"), "", "number")
ROW("color, tint, a colour", "l", "How light the colour is, from 0 (black) to 100 (white).",
    "a number from 0 to 100 in whole hundredths, a finer one refused, with `a` and `b`", "no",
    REQUIRED, "required", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:(l:@,a:0,b:0)"),
    S(INTEGER, "60") S(FRACTION, "62.5"), REFUSED("101", "-1", "50%", "60.125"), "", "number")
ROW("color, tint, a colour", "a", "From green (negative) to red (positive).",
    "a number from -128 to 127 in whole hundredths, a finer one refused, with `l` and `b`", "no",
    REQUIRED, "required", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:(l:50,a:@,b:0)"),
    S(INTEGER, "60") S(FRACTION, "-62.5"), REFUSED("128", "-129", "50%", "60.125"), "", "number")
ROW("a colour", "spot", "The name of a special ink, printed from a plate of its own.",
    "a String: the name of an ink of its own, with `fallback`", "no", REQUIRED, "required", "",
    GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:(spot:@,fallback:(c:0%,m:60%,y:80%,k:0%))"),
    S(STRING, "\"Ink\""), REFUSED("\"\""), "", "")
ROW("a colour", "fallback", "The CMYK colour that stands for the special ink where it is not used.",
    "a colour of `c`, `m`, `y` and `k`: what stands for the `spot` ink where it is not used", "no",
    REQUIRED, "required", "", GRAPH,
    RECTANGLE("x:0in,y:0in,width:1in,height:1in,fill:(spot:\"Ink\",fallback:@)"),
    S(RECORD, "(c:0%,m:60%,y:80%,k:0%)"), REFUSED("(r:0,g:0,b:0)"), "", "colour")
/* Where an object stands: on its page's layers, or in the text it is written in. */
ROW("frame, image, group, rectangle, ellipse, line, path, union, intersect, subtract, declared "
    "outline, artwork's use, paginate",
    "layer", "The document layer it is painted on.",
    "a declared layer's name, on an object directly on its page and on a paginate's text "
    "(LANGUAGE \"Layers and output\")",
    "no", DERIVED, "the document's `default-layer`", "", GRAPH,
    "\\document(layers:[back,front],default-layer:back)\n\\page(p,width:8in,height:9in){\n\\frame("
    "x:0in,y:0in,width:1in,height:1in,layer:@){x}\n}",
    S(SYMBOL, "front"), REFUSED("middle", "\"front\""), "", "layer")
ROW("frame, image, group, rectangle, ellipse, line, path, union, intersect, subtract, declared "
    "outline, artwork's use",
    "style", "An object style to start from; the options written here go before it.",
    "a declared style's name: its object options, below the object's own", "no", DERIVED,
    "its `for:` styles", "", GRAPH,
    "\\style(s,fill:black)\n\\page(p,width:8in,height:9in){\n\\frame(x:0in,y:0in,width:1in,height:"
    "1in,style:@){x}\n}",
    S(SYMBOL, "s"), REFUSED("t", "1"), "", "style")
ROW("image, group, rectangle, ellipse, line, path, artwork's use", "align",
    "Where an object written in text stands across its column.",
    "`start`, `center`, `end`, `left`, `right`, `outside` or `inside`: where an object written in "
    "text stands across its column, off its line (LANGUAGE \"Anchored objects\")",
    "the nearest element round it that says a place", WRITTEN, "center", "", EVALUATION,
    STORY("x\n\n\\image(\"f.png\",anchor:above,align:@)\n\ny"), S(SYMBOL, "end") S(SYMBOL, "right"),
    REFUSED("justify", "1in"), "start, center, end, outside, inside, left, right", "")
ROW("image, group, rectangle, ellipse, line, path, artwork's use", "span",
    "How many of its frame's columns an object written in text reaches across.",
    "`none`, `all` of its frame's columns or 2 or more of them from the first: how far an object "
    "written "
    "in text reaches, off its line",
    "no", WRITTEN, "none", "", EVALUATION,
    STORY("x\n\n\\image(\"f.png\",anchor:above,span:@)\n\ny"),
    S(NONE, "none") S(SYMBOL, "all") S(INTEGER, "2"), REFUSED("1", "some"), "all", "number")
ROW("group, artwork's use", "alt",
    "What the drawing shows, for readers who cannot see it; empty text marks decoration.",
    "a String describing it in text; an empty String marks decoration", "no", DERIVED, "absent", "",
    EVALUATION,
    STORY("x\n\n\\group(anchor:above,alt:@){\\rectangle(width:1in,height:1in,fill:black)}\n\ny"),
    S(STRING, "\"The ford\""), REFUSED(NULL), "", "")
ROW("line", "overprint", "Whether the line prints over what lies under it instead of replacing it.",
    "none, stroke or both: whether the line prints over what is under it, `both` as `stroke`; "
    "none when omitted",
    "its object style: its `style:` chain, then `for:` styles", WRITTEN, "none", "", GRAPH,
    LINE("to:(x:1in,y:0in),overprint:@"), S(SYMBOL, "stroke") S(NONE, "none"),
    REFUSED("fill", "true"), "stroke, both", "")
ROW("line", "to", "Where the line ends: a point, or an object or a point of it.",
    "a record of `x` and `y`: the line's end, in its own coordinates, whose origin is its start; "
    "or "
    "the name of an object, or a point of one, as `from` takes",
    "no", REQUIRED, "required", "", GRAPH, TIED("from:box,to:@"),
    S(RECORD, "(x:1in,y:0in)") S(SYMBOL, "other") S(SYMBOL, "other.center"),
    REFUSED("(x:1in)", "(x:0in,y:0in)", "gone", "none", "1in"), "*", "record, object")
ROW("line", "route", "Whether the line goes straight or with right angles.",
    "straight or elbow: elbow draws level and upright pieces only; straight when omitted",
    "its object style: its `style:` chain, then `for:` styles", WRITTEN, "straight", "", GRAPH,
    LINE("to:(x:1in,y:1in),route:@"), S(SYMBOL, "elbow") S(SYMBOL, "straight"),
    REFUSED("curved", "none", "true"), "straight, elbow", "")
ROW("line", "turn-at", "How far from its start a line with right angles first turns.",
    "a positive absolute Length along its first piece; ignored on a straight line, and where the "
    "line would need a turn more",
    "its object style: its `style:` chain, then `for:` styles", DERIVED,
    "the middle of the gap it crosses", "", GRAPH, LINE("to:(x:1in,y:1in),route:elbow,turn-at:@"),
    S(LENGTH, "4mm"), REFUSED("0pt", "-1mm", "20%"), "", "number")
ROW("line", "corner", "How far the turns of a line with right angles are rounded.",
    "a nonnegative absolute Length, the radius of every turn, less where a piece is too short for "
    "it; ignored on a straight line",
    "its object style: its `style:` chain, then `for:` styles", WRITTEN, "0pt", "", GRAPH,
    LINE("to:(x:1in,y:1in),route:elbow,corner:@"), S(LENGTH, "2mm"),
    REFUSED("-1mm", "(top-left:1mm)"), "", "number")
ROW("line", "label-at", "How far along the line its label stands.",
    "a nonnegative absolute Length from the line's start, or a Ratio of the line from 0% to 100%; "
    "ignored without a label",
    "its object style: its `style:` chain, then `for:` styles", DERIVED,
    "the middle of its longest piece", "the line's length", GRAPH,
    LINE("to:(x:1in,y:0in),label-at:@){x}\\line(to:(x:1in,y:1in)"),
    S(LENGTH, "5mm") S(RATIO, "20%"), REFUSED("-1mm", "120%", "middle"), "", "number")
ROW("line", "label-side", "Which side of the line its label stands on.",
    "top, bottom, left, right or center; center is on the line, which stops on both sides of the "
    "label; ignored without a label",
    "its object style: its `style:` chain, then `for:` styles", DERIVED,
    "above a level piece, right of an upright one", "", GRAPH,
    LINE("to:(x:1in,y:0in),label-side:@){x}\\line(to:(x:1in,y:1in)"),
    S(SYMBOL, "bottom") S(SYMBOL, "center"), REFUSED("middle", "none"),
    "top, bottom, left, right, center", "")
ROW("line", "label-style", "The style that the line's label is set in.",
    "a declared style's name, its text and paragraph properties; ignored without a label",
    "its object style: its `style:` chain, then `for:` styles", DERIVED, "the document's text", "",
    GRAPH,
    "\\style(s,font-size:8pt)\n" LINE("to:(x:1in,y:0in),label-style:@){x}\\line(to:(x:1in,y:1in)"),
    S(SYMBOL, "s"), REFUSED("gone", "none"), "", "style")
ROW("to", "via",
    "A point that the curve passes through halfway; without one the piece is straight.",
    "a record of `x` and `y`: a point the curve passes through halfway", "no", DERIVED,
    "none: a straight line", "", GRAPH, SEGMENTS("\\to(x:1in,y:0in,via:@)"),
    S(RECORD, "(x:0.5in,y:1in)"), REFUSED("(x:1in)"), "", "")
ROW("to", "controls",
    "Two points the curve is drawn towards: first leaving its start, then nearing its end.",
    "a list of two records of `x` and `y`: the curve leaves its start towards the first and comes "
    "to its end from the second",
    "no", DERIVED, "none: a straight line", "", GRAPH, SEGMENTS("\\to(x:1in,y:0in,controls:@)"),
    S(LIST, "[(x:0in,y:1in),(x:1in,y:1in)]"), REFUSED("(x:1in,y:1in)", "[(x:1in,y:1in)]"), "", "")
ROW("to", "radius", "The radius of the circle that the piece runs along, as an arc.",
    "a positive absolute Length, or a record of `x` and `y`, an ellipse's two: the piece is an "
    "arc, "
    "and a radius less than half as long as the way to its end does not reach",
    "no", DERIVED, "none: a straight line", "", GRAPH, SEGMENTS("\\to(x:1in,y:0in,radius:@)"),
    S(LENGTH, "1in") S(RECORD, "(x:1in,y:2in)"), REFUSED("0in", "0.25in", "(x:1in)"), "", "number")
ROW("to", "direction", "Which way round the arc runs.",
    "clockwise or counterclockwise, beside `radius`", "no", WRITTEN, "clockwise", "", GRAPH,
    SEGMENTS("\\to(x:1in,y:0in,radius:1in,direction:@)"), S(SYMBOL, "counterclockwise"),
    REFUSED("left"), "clockwise, counterclockwise", "")
ROW("to", "long", "Whether the arc takes the longer way round to its end.",
    "a Boolean, beside `radius`", "no", WRITTEN, "false", "", GRAPH,
    SEGMENTS("\\to(x:1in,y:0in,radius:1in,long:@)"), S(BOOLEAN, "true"), REFUSED("yes"), "", "")
ROW("group", "origin", "The point the group turns and scales about.",
    "a record of `x` and `y`: the point the group turns and scales about, in its local "
    "coordinates",
    "no", WRITTEN, "(x:0in,y:0in)", "", GRAPH, GROUP("origin:@"), S(RECORD, "(x:1in,y:1in)"),
    REFUSED("(z:1in)"), "", "")
ROW("group", "matrix",
    "Six numbers that turn, scale and move the group, in place of the options that do.",
    "a list, `[a, b, c, d, e, f]`, four Scalars and two Lengths: the whole transform, instead of "
    "the other options that turn, scale and move",
    "no", DERIVED, "no transform", "", GRAPH, GROUP("matrix:@"), S(LIST, "[1,0,0,1,0in,0in]"),
    REFUSED("[1,0,0,1]", "[1,0,0,0,0in,0in]"), "", "")
/* What holds text, and the document (LANGUAGE §7). */
ROW("paginate, story, frame", "text-style", "The style its text starts in.",
    "a declared style's name: the style its text starts in", "no", DERIVED, "the document's style",
    "", GRAPH, "\\style(s,italic:true)\n" PAGINATE("text-style", ""), S(SYMBOL, "s"),
    REFUSED("t", "1"), "", "style")
ROW("paginate, document", "columns", "How many columns the text runs in.",
    "a whole number, 1 or more", "the document", WRITTEN, "1", "", GRAPH, PAGINATE("columns", ""),
    S(INTEGER, "2"), REFUSED("0", "4294967295"), "", "number")
ROW("paginate, document, page", "numbering",
    "How page numbers are written, such as `roman` or \"A-{n}\".",
    "a counter style's name, none, or a format with text only before the number, such as "
    "\"A-{n}\"",
    "its paginate, then the document", INHERITED, "the document's, else `arabic`", "", GRAPH,
    PAGINATE("numbering", ""), S(SYMBOL, "roman") S(NONE, "none") S(STRING, "\"A-{n}\""),
    REFUSED("\"{n} of 3\"", "greek"), "arabic, roman, upper-roman, alpha, upper-alpha, symbols", "")
ROW("paginate, page", "start", "The number its first page counts as.",
    "a whole number from 1: the number its first page counts as", "no", DERIVED,
    "one more than the page before", "", GRAPH, PAGINATE("start", ""), S(INTEGER, "9"),
    REFUSED("0", "1.5"), "", "number")
ROW("paginate, document", "decorations",
    "Artworks drawn on every page, or on the first, left, right or other pages.",
    "none, a declared artwork's name or use, a list of them, or a record of them by page: "
    "`first`, `left`, `right` and `rest`",
    "its paginate, then the document", WRITTEN, "none", "", GRAPH,
    "\\artwork(emblem){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:black)}\n" PAGINATE(
        "decorations", ""),
    S(SYMBOL, "emblem") S(NONE, "none") S(RECORD, "(first:none,rest:emblem)") S(LIST, "[emblem]"),
    REFUSED("folio", "(top:emblem)"), "", "artwork")
ROW("page", "decorations", "Artworks drawn on the page, behind what it holds.",
    "none, an artwork's name, a use of one, a list of them, or a record of them by page side: "
    "`left`, `right` and `rest`",
    "its paginate, then the document", INHERITED, "its paginate's, else the document's", "", GRAPH,
    "\\artwork(emblem){\\rectangle(x:0in,y:0in,width:1in,height:1in)}\n\\page(p,decorations:@){}",
    S(SYMBOL, "emblem") S(NONE, "none") S(LIST, "[emblem]") S(RECORD, "(rest:emblem)"),
    REFUSED("nowhere", "(first:emblem)"), "", "artwork")
ROW("paginate, document", "decorations.first", "Artworks drawn on the first page.",
    "none, an artwork's name, a use of one, or a list of them", "no", DERIVED,
    "as the page's side has it, else as `rest`", "", GRAPH,
    "\\document(binding:left)\n\\artwork(emblem){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:"
    "black)}\n\\paginate(body,decorations:(first:@)){x}",
    S(SYMBOL, "emblem") S(NONE, "none") S(LIST, "[emblem]"), REFUSED("nowhere"), "", "artwork")
ROW("paginate, document, page", "decorations.left", "Artworks drawn on left pages.",
    "none, an artwork's name, a use of one, or a list of them", "no", DERIVED, "as `rest`", "",
    GRAPH,
    "\\document(binding:left)\n\\artwork(emblem){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:"
    "black)}\n\\paginate(body,decorations:(left:@)){x}",
    S(SYMBOL, "emblem") S(NONE, "none") S(LIST, "[emblem]"), REFUSED("nowhere"), "", "artwork")
ROW("paginate, document, page", "decorations.right", "Artworks drawn on right pages.",
    "none, an artwork's name, a use of one, or a list of them", "no", DERIVED, "as `rest`", "",
    GRAPH,
    "\\document(binding:left)\n\\artwork(emblem){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:"
    "black)}\n\\paginate(body,decorations:(right:@)){x}",
    S(SYMBOL, "emblem") S(NONE, "none") S(LIST, "[emblem]"), REFUSED("nowhere"), "", "artwork")
ROW("paginate, document, page", "decorations.rest",
    "Artworks drawn on every page no other part names.",
    "none, an artwork's name, a use of one, or a list of them", "no", DERIVED,
    "none: an outer one's", "", GRAPH,
    "\\document(binding:left)\n\\artwork(emblem){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:"
    "black)}\n\\paginate(body,decorations:(rest:@)){x}",
    S(SYMBOL, "emblem") S(NONE, "none") S(LIST, "[emblem]"), REFUSED("nowhere"), "", "artwork")
ROW("paginate, document", "header",
    "The text above the text area of every page, or of the first, left, right or other pages.",
    "text in braces, none, or a record of them by page: `first`, `left`, `right` and `rest`",
    "its paginate, then the document", WRITTEN, "none", "", GRAPH, PAGINATE("header", ""),
    S(CONTENT, "{Draft}") S(NONE, "none") S(RECORD, "(first:none,rest:{Draft})"),
    REFUSED("\"Draft\"", "(top:{Draft})"), "", "")
ROW("page", "header", "The text above the page's text area.",
    "text in braces, none, or a record of them by page side: `left`, `right` and `rest`",
    "its paginate, then the document", INHERITED, "its paginate's, else the document's", "", GRAPH,
    "\\page(p,header:@){}", S(CONTENT, "{Draft}") S(NONE, "none") S(RECORD, "(rest:{Draft})"),
    REFUSED("\"Draft\"", "(first:{Draft})"), "", "")
ROW("paginate, document", "footer",
    "The text below the text area of every page, such as `{\\page-number}`.",
    "text in braces, none, or a record of them by page: `first`, `left`, `right` and `rest`",
    "its paginate, then the document", WRITTEN, "none", "", GRAPH, PAGINATE("footer", ""),
    S(CONTENT, "{\\page-number}") S(NONE, "none") S(RECORD, "(first:none,rest:{\\page-number})"),
    REFUSED("\"Draft\"", "(top:{Draft})"), "", "")
ROW("page", "footer", "The text below the page's text area, such as `{\\page-number}`.",
    "text in braces, none, or a record of them by page side: `left`, `right` and `rest`",
    "its paginate, then the document", INHERITED, "its paginate's, else the document's", "", GRAPH,
    "\\page(p,footer:@){}", S(CONTENT, "{Draft}") S(NONE, "none") S(RECORD, "(rest:{Draft})"),
    REFUSED("\"Draft\"", "(first:{Draft})"), "", "")
ROW("paginate, document", "header.first", "The text above the text area of the first page.",
    "text in braces, or none", "no", DERIVED, "as the page's side has it, else as `rest`", "",
    GRAPH, "\\document(binding:left)\n\\paginate(body,header:(first:@)){x}",
    S(CONTENT, "{Draft}") S(NONE, "none"), REFUSED("\"Draft\""), "", "")
ROW("paginate, document, page", "header.left", "The text above the text area of a left page.",
    "text in braces, or none", "no", DERIVED, "as `rest`", "", GRAPH,
    "\\document(binding:left)\n\\paginate(body,header:(left:@)){x}",
    S(CONTENT, "{Draft}") S(NONE, "none"), REFUSED("\"Draft\""), "", "")
ROW("paginate, document, page", "header.right", "The text above the text area of a right page.",
    "text in braces, or none", "no", DERIVED, "as `rest`", "", GRAPH,
    "\\document(binding:left)\n\\paginate(body,header:(right:@)){x}",
    S(CONTENT, "{Draft}") S(NONE, "none"), REFUSED("\"Draft\""), "", "")
ROW("paginate, document, page", "header.rest",
    "The text above the text area of every page no other part names.", "text in braces, or none",
    "no", DERIVED, "none: an outer one's", "", GRAPH,
    "\\document(binding:left)\n\\paginate(body,header:(rest:@)){x}",
    S(CONTENT, "{Draft}") S(NONE, "none"), REFUSED("\"Draft\""), "", "")
ROW("paginate, document", "footer.first", "The text below the text area of the first page.",
    "text in braces, or none", "no", DERIVED, "as the page's side has it, else as `rest`", "",
    GRAPH, "\\document(binding:left)\n\\paginate(body,footer:(first:@)){x}",
    S(CONTENT, "{Draft}") S(NONE, "none"), REFUSED("\"Draft\""), "", "")
ROW("paginate, document, page", "footer.left", "The text below the text area of a left page.",
    "text in braces, or none", "no", DERIVED, "as `rest`", "", GRAPH,
    "\\document(binding:left)\n\\paginate(body,footer:(left:@)){x}",
    S(CONTENT, "{Draft}") S(NONE, "none"), REFUSED("\"Draft\""), "", "")
ROW("paginate, document, page", "footer.right", "The text below the text area of a right page.",
    "text in braces, or none", "no", DERIVED, "as `rest`", "", GRAPH,
    "\\document(binding:left)\n\\paginate(body,footer:(right:@)){x}",
    S(CONTENT, "{Draft}") S(NONE, "none"), REFUSED("\"Draft\""), "", "")
ROW("paginate, document, page", "footer.rest",
    "The text below the text area of every page no other part names.", "text in braces, or none",
    "no", DERIVED, "none: an outer one's", "", GRAPH,
    "\\document(binding:left)\n\\paginate(body,footer:(rest:@)){x}",
    S(CONTENT, "{Draft}") S(NONE, "none"), REFUSED("\"Draft\""), "", "")
ROW("page", "x", "How far right the page stands in a spread whose pages are placed freely.",
    "a signed absolute Length: where the page stands in a `free` spread, and there alone; `y` "
    "with it",
    "no", WRITTEN, "0in", "", GRAPH,
    "\\spread(arrange:free){\\page(p,x:0in,y:0in){}\\page(q,y:0in,x:@){}}", S(LENGTH, "8in"),
    REFUSED("1em"), "", "number")
ROW("page", "y", "How far down the page stands in a spread whose pages are placed freely.",
    "a signed absolute Length: where the page stands in a `free` spread, and there alone; `x` "
    "with it",
    "no", WRITTEN, "0in", "", GRAPH,
    "\\spread(arrange:free){\\page(p,x:0in,y:0in){}\\page(q,x:8in,y:@){}}", S(LENGTH, "1in"),
    REFUSED("1em"), "", "number")
ROW("story", "through", "The frames the text runs through, in this order.",
    "a frame's id, or a list of them: the frames the story runs through, in that order", "no",
    REQUIRED, "required", "", GRAPH,
    "\\story(t,through:@){x}\n\\page(p,width:8in,height:9in){\n\\frame(f,x:0in,y:0in,width:1in,"
    "height:1in)\n}",
    S(SYMBOL, "f") S(LIST, "[f]"), REFUSED("g", "\"f\""), "", "frame")
ROW("document", "title", "The document's title, written into its PDF.",
    "a String: the document's title, written into its PDF", "no", DERIVED,
    "the text of its `\\title`", "", GRAPH, DOCUMENT("title"), S(STRING, "\"The Lower Reach\""),
    REFUSED(NULL), "", "")
ROW("document", "author", "Who wrote the document, written into its PDF.",
    "a String: who wrote the document, written into its PDF", "no", DERIVED,
    "the text of its `\\author`s", "", GRAPH, DOCUMENT("author"), S(STRING, "\"A. Weir\""),
    REFUSED(NULL), "", "")
ROW("document", "description", "What the document is about, written into its PDF.",
    "a String: what the document is about, written into its PDF", "no", DERIVED, "none", "", GRAPH,
    DOCUMENT("description"), S(STRING, "\"A survey of the river\""), REFUSED(NULL), "", "")
ROW("document", "keywords", "Words to find the document by, written into its PDF.",
    "a String, or a list of them: words to find the document by, written into its PDF", "no",
    DERIVED, "none", "", GRAPH, DOCUMENT("keywords"),
    S(STRING, "\"river\"") S(LIST, "[\"river\",\"tide\"]"), REFUSED("[1]"), "", "")
ROW("document", "date", "The document's date, which `\\today` writes.",
    "a String, a day as \"2026-12-14\": what `\\today` writes", "no", DERIVED,
    "the day it is composed", "", GRAPH, DOCUMENT("date"), S(STRING, "\"2026-12-14\""),
    REFUSED("\"14 December\"", "\"2026-13-01\""), "", "")
ROW("document", "cmyk-profile",
    "The ICC profile of the printing that its CMYK colours are made for.",
    "a String: a relative project path ending in .icc or .icm, the printing condition its CMYK "
    "colours are for",
    "no", DERIVED, "none: device CMYK", "the project", GRAPH, DOCUMENT("cmyk-profile"),
    S(STRING, "\"f.icc\""), REFUSED("\"../f.icc\"", "\"f.png\""), "", "profile file")
ROW("document", "layers", "The document's layers, the lowest first.",
    "a list of names, the lowest first: the layers its pages paint in; `default-layer` is "
    "required with them",
    "no", DERIVED, "one layer", "", GRAPH, "\\document(layers:@,default-layer:back)\n" STORY("x"),
    S(SYMBOL, "back") S(LIST, "[back,front]"), REFUSED("[back,back]", "\"back\""), "*", "")
ROW("document", "default-layer", "The layer of everything that names none.",
    "one of its `layers`: the layer of what names none; required with `layers`", "no", REQUIRED,
    "required with `layers`", "", GRAPH,
    "\\document(layers:[back,front],default-layer:@)\n" STORY("x"), S(SYMBOL, "front"),
    REFUSED("middle", "\"front\""), "", "layer")
ROW("document", "non-printing", "Layers that are laid out but never printed or exported.",
    "one of its `layers`, or a list of them: laid out, and never printed", "no", DERIVED, "none",
    "", GRAPH, "\\document(layers:[back,front],default-layer:back,non-printing:@)\n" STORY("x"),
    S(SYMBOL, "front") S(LIST, "[front]"), REFUSED("middle", "[front,front]"), "", "layer")
ROW("document", "reading-order",
    "The texts that are read first, in this order, for example by a screen reader.",
    "a paginate's or story's id, or a list of them: the texts read first, in that order", "no",
    DERIVED, "page order", "", GRAPH, DOCUMENT("reading-order"),
    S(SYMBOL, "body") S(LIST, "[body]"), REFUSED("nowhere", "[body,body]"), "", "story")
ROW("document", "style", "A style for the whole document, under the options written here.",
    "a declared style's name: the style the document's own options are written over", "no", DERIVED,
    "none", "", GRAPH, "\\style(s,italic:true)\n" DOCUMENT("style"), S(SYMBOL, "s"),
    REFUSED("t", "1"), "", "style")
ROW("use", "library", "The library's name, written before the names it gives: `house.body`.",
    "a name, the subject: what the library's own names are written after, `house.body`", "no",
    REQUIRED, "required: the library's name", "", GRAPH, "\\use(@,file:\"l.litryn\")\n" STORY("x"),
    S(SYMBOL, "house"), REFUSED(NULL), "*", "")
ROW("use", "file", "The library's file, a file of the project.",
    "a String: a relative project path ending in .litryn", "no", REQUIRED, "required",
    "the project", GRAPH, "\\use(house,file:@)\n" STORY("x"), S(STRING, "\"l.litryn\""),
    REFUSED("\"../l.litryn\"", "\"l.txt\""), "", "library file")
ROW("include", "file", "The file to take in, a file of the project.",
    "a String, the subject: a relative project path ending in .litryn", "no", REQUIRED, "required",
    "the project", GRAPH, "\\include(@)\n" STORY("x"), S(STRING, "\"l.litryn\""),
    REFUSED("\"../l.litryn\"", "\"l.txt\""), "", "chapter file")
/* Declarations (LANGUAGE §5, §6, §9). */
ROW("artwork", "name", "The name that places the artwork when it is written as a command.",
    "a name, the subject: what is written as a command to place the artwork", "no", REQUIRED,
    "required: its name", "", GRAPH,
    "\\artwork(@){\\rectangle(width:1in,height:1in,fill:black)}\n" STORY("x"), S(SYMBOL, "emblem"),
    REFUSED("group", "\"emblem\""), "*", "")
ROW("artwork", "inputs",
    "What can be set each time the artwork is placed, each with its default or its type.",
    "a record of the artwork's inputs, each a name and its default, or its type where it has none "
    "(LANGUAGE §3)",
    "no", WRITTEN, "()", "", GRAPH,
    "\\artwork(emblem,inputs:@){\\rectangle(width:1in,height:1in,fill:black)}\n" STORY("x"),
    S(RECORD, "(tone:black,size:length)"), REFUSED("tone"), "", "")
ROW("choice", "values",
    "The words or values to choose from; the first is taken when none is given.",
    "a list of words or of values of one kind, the subject: what an input may be, the first when "
    "none is given",
    "no", REQUIRED, "required", "", GRAPH,
    "\\artwork(emblem,inputs:(side:\\choice(@))){\\rectangle(width:1in,height:1in,fill:black)}"
    "\n" STORY("x"),
    S(LIST, "[left,right]"), REFUSED("[left,left]", "[]"), "*", "")
ROW("style", "name", "The name that text and objects take the style by.",
    "a name, the subject: what `style:` and `base:` name the style by", "no", DERIVED,
    "none: a style with `for:` alone", "", GRAPH, "\\style(@,italic:true)\n" STORY("x"),
    S(SYMBOL, "s"), REFUSED("\"s\""), "*", "")
ROW("style", "for", "What has this style without naming it, such as `\\heading(level: 2)`.",
    "an element, `\\heading`, `\\heading(level: 2)` or `\\frame`: the style is the look of every "
    "one of them (LANGUAGE \"Matching\")",
    "no", DERIVED, "none: it applies where it is named", "", GRAPH,
    "\\style(for:@)\n" STORY("\\heading{x}"), , REFUSED("heading", "\\nosuch"), "",
    "\\heading, \\emph, \\strong, \\quote, \\title, \\author, \\list, \\item, \\link, \\verb, "
    "\\verbatim, \\equation, \\figure, \\caption, \\table, \\row, \\cell, \\contents, \\footnote, "
    "\\endnote, \\frame, \\image, \\line, \\rectangle, \\ellipse, \\path, \\union, \\intersect, "
    "\\subtract, \\group, \\header, \\footer")
ROW("matched heading, matched list, matched contents", "level",
    "Only those that deep: `for: \\heading(level: 2)`.",
    "a whole number from 1 to 6; of any level when omitted", "no", DERIVED, "of any level", "",
    GRAPH, "\\style(for:\\heading(level:@),italic:true)\n" STORY("\\heading(level:2){x}"),
    S(INTEGER, "2"), REFUSED("0", "7", "1.5"), "", "number")
ROW("matched list", "kind", "Only those with bullets, or only those with numbers.",
    "bulleted or numbered; of either kind when omitted", "no", DERIVED, "of either kind", "", GRAPH,
    "\\style(for:\\list(kind:@),italic:true)\n" STORY("\\list{\\item{x}}"), S(SYMBOL, "numbered"),
    REFUSED("ordered", "left"), "bulleted, numbered", "")
ROW("matched figure", "kind", "Only the figures of that kind, such as `plate`.",
    "any word; of any kind when omitted", "no", DERIVED, "of any kind", "", GRAPH,
    "\\style(for:\\figure(kind:@),numbering:\"{n}\")\n" STORY("x"), S(SYMBOL, "plate"),
    REFUSED(NULL), "*", "")
ROW("style", "base", "The style that gives whatever this one leaves out.",
    "a declared style's name: what this style sets nothing for is taken from there", "no", DERIVED,
    "none", "", GRAPH, "\\style(s,italic:true)\n\\style(u,base:@)\n" STORY("\\format(u){x}"),
    S(SYMBOL, "s"), REFUSED("t", "1"), "", "style")
ROW("style", "reset-at", "The heading at which the counter starts again.",
    "none, or a heading, `\\heading(level: 1)`: where the counter of what the style is for starts "
    "again",
    "no", DERIVED, "the headings its format reads", "", GRAPH,
    "\\style(for:\\figure,reset-at:@)\n" STORY("\\figure{\\image(\"f.png\")\\caption{c}}"),
    S(NONE, "none"), REFUSED("page"), "", "\\heading")
ROW("command", "name", "The name the command is written by.",
    "a name, the subject: what is written as the command", "no", REQUIRED, "required: its name", "",
    EVALUATION, "\\command(@){return \"a\"}\n" STORY("x"), S(SYMBOL, "k"),
    REFUSED("heading", "\"k\""), "*", "")
ROW("command", "inputs",
    "What can be set each time the command is written, each with its default or its type.",
    "a record of the command's inputs, each a name and its default, or its type where it has none "
    "(LANGUAGE §3)",
    "no", WRITTEN, "()", "", EVALUATION, "\\command(k,inputs:@){return \"a\"}\n" STORY("x"),
    S(RECORD, "(n:1,depth:string)"), REFUSED("n", "(end:1)"), "", "")
ROW("command", "subject", "The input that is written first, without its name.",
    "one of its inputs: the one written first without its name", "no", DERIVED, "none", "",
    EVALUATION, "\\command(k,inputs:(n:1),subject:@){return \"a\"}\n" STORY("x"), S(SYMBOL, "n"),
    REFUSED("m", "\"n\""), "", "input")
ROW("command", "takes",
    "The text in braces that it takes: within a line, whole paragraphs, or none.",
    "inline, blocks or none: the text in braces it takes, `body` in its Lua", "no", WRITTEN, "none",
    "", EVALUATION, "\\command(k,takes:@){return \"a\"}\n" STORY("x"),
    S(SYMBOL, "inline") S(NONE, "none"), REFUSED("block"), "inline, blocks", "")
ROW("command", "returns", "What it makes: words in a line, paragraphs, a drawing or a value.",
    "inline, blocks, visual, or a value's type (length, percentage, angle, number, integer, "
    "string, boolean, symbol, color, paint, geometry or list): what it makes, and so where it is "
    "written",
    "no", WRITTEN, "inline", "", EVALUATION, "\\command(k,returns:@){return \"a\"}\n" STORY("x"),
    S(SYMBOL, "length"), REFUSED("block"),
    "inline, blocks, visual, length, percentage, angle, number, integer, string, boolean, symbol, "
    "color, paint, geometry, list",
    "")
ROW("command", "value", "What it stands for, worked out from its inputs, such as `n * 4.5mm`.",
    "an expression over its inputs, `n * 4.5mm`: what the command is, worked out without Lua", "no",
    REQUIRED, "required without Lua in braces", "", EVALUATION,
    "\\command(k,inputs:(n:1),value:@)\n" STORY("x"),
    S(INTEGER, "2") S(FRACTION, "0.5") S(LENGTH, "4.5mm") S(EM, "2em") S(RATIO, "10%")
        S(ANGLE, "5deg") S(SYMBOL, "n"),
    REFUSED(NULL), "", "input")
ROW("linear-gradient, radial-gradient", "stops",
    "The colours in order, evenly spaced or each with its own place.",
    "a list of two or more colours, evenly spaced, or of records of `paint` and `at`, the subject",
    "no", REQUIRED, "required", "", GRAPH,
    "\\let(g:\\linear-gradient(@))\n\\page(p,width:8in,height:9in){\n\\rectangle(width:1in,height:"
    "1in,fill:g)\n}",
    S(LIST, "[black,white]"), REFUSED("[black]", "[1pt,2pt]"), "black, white, paper, registration",
    "colour")
ROW("linear-gradient, radial-gradient", "stops.paint", "The colour at that place of the gradient.",
    "a colour or a tint; the stops of one gradient share a colour space", "no", REQUIRED,
    "required", "", GRAPH,
    "\\let(g:\\linear-gradient([(at:0%,paint:white),(at:50%,paint:@)]))\n\\page(p,width:8in,height:"
    "9in){\n\\rectangle(width:1in,height:1in,fill:g)\n}",
    S(SYMBOL, "black") S(COLOR, "#0a0ac8") S(RECORD, "(c:0%,m:60%,y:80%,k:0%)"),
    REFUSED("1pt", "plum"), "black, white, paper, registration", "colour")
ROW("linear-gradient, radial-gradient", "stops.at", "How far along the gradient the colour is.",
    "a Ratio from 0% to 100%, none below the one before it", "no", REQUIRED, "required", "", GRAPH,
    "\\let(g:\\linear-gradient([(at:0%,paint:black),(paint:white,at:@)]))\n\\page(p,width:8in,"
    "height:9in){\n\\rectangle(width:1in,height:1in,fill:g)\n}",
    S(RATIO, "50%"), REFUSED("120%", "1in"), "", "number")
ROW("linear-gradient", "angle",
    "The way the colours change: 0deg from left to right, turning counter-clockwise.",
    "an Angle: the way its colours change, 0deg from left to right, counter-clockwise", "no",
    WRITTEN, "0deg", "", GRAPH,
    "\\let(g:\\linear-gradient([black,white],angle:@))\n\\page(p,width:8in,height:9in){"
    "\n\\rectangle(width:1in,height:1in,fill:g)\n}",
    S(ANGLE, "90deg"), REFUSED("90"), "", "number")
ROW("tint, color", "color", "The colour, by name or by its parts.",
    "a colour, the subject: a built-in or declared one's name, a record of its parts, or its parts "
    "written in its place",
    "no", REQUIRED, "required, or the colour's parts", "", GRAPH,
    "\\let(t:\\tint(@,amount:40%))\n\\page(p,width:8in,height:9in){\n\\rectangle(width:1in,height:"
    "1in,fill:t)\n}",
    S(SYMBOL, "black") S(RECORD, "(r:0,g:0,b:0)") S(COLOR, "#000000"), REFUSED("nosuch"),
    "black, white, paper, registration", "colour")
ROW("tint", "amount", "How much of the colour is left: 100% is all of it.",
    "a Ratio from 0% to 100%: how much of the colour is left", "no", REQUIRED, "required",
    "ratio: the colour", GRAPH,
    "\\let(t:\\tint(black,amount:@))\n\\page(p,width:8in,height:9in){\n\\rectangle(width:1in,"
    "height:1in,fill:t)\n}",
    S(RATIO, "40%"), REFUSED("101%", "-1%"), "", "number")
/* Text and what stands in it (LANGUAGE §6, §8). */
ROW("text", "features",
    "OpenType features by their tags: `\"zero\"` turns one on, `\"-calt\"` turns one off.",
    "a String, or a list of them: the tags of OpenType features no other option sets, `\"zero\"` "
    "on and `\"-calt\"` off (LANGUAGE \"OpenType\")",
    inherit, DERIVED, "none", "", EVALUATION, STORY("\\format(features:@){x}"),
    S(STRING, "\"zero\"") S(LIST, "[\"zero\",\"-calt\"]"),
    REFUSED("\"long-tag\"", "[\"zero\",\"zero\"]"), "", "")
ROW("text", "stylistic-sets", "The numbers of the font's sets of alternative letter shapes to use.",
    "a whole number from 1 to 20, or a list of them: the font's stylistic sets that are on",
    inherit, DERIVED, "none", "", EVALUATION, STORY("\\format(stylistic-sets:@){x}"),
    S(INTEGER, "3") S(LIST, "[1,3]"), REFUSED("0", "21"), "", "number")
ROW("paragraph", "tab-stops",
    "Where tabs stop along the line, how text stands there and what fills the gap.",
    "an absolute Length, a stop's place; a record of its `at`, `align` and `leader`, the text "
    "that fills up to it; or a list of these",
    inherit, DERIVED, "none: stops at every `tab-size`", "", GRAPH, PARAGRAPH("tab-stops"),
    S(LENGTH, "1in") S(RECORD, "(at:1in)") S(LIST, "[1in,(at:2in,align:end)]"),
    REFUSED("(align:end)", "1em"), "end", "")
ROW("composition", "protrusion-amounts",
    "How far each of some characters hangs out, in place of the usual amounts.",
    "a record, or a list of them, each its `characters` and how far they hang out at the `left` "
    "and the `right`",
    inherit, DERIVED, "the face's own amounts, else microtype's", "", EVALUATION,
    COMPOSITION("", "protrusion-amounts", ""),
    S(RECORD, "(characters:\"A\",left:50%)") S(LIST, "[(characters:\"A\",left:50%)]"),
    REFUSED("\"A\""), "", "")
ROW("link", "target", "Where the link leads: the id of a place in the document, or an address.",
    "an element's id, or a String, an address that names its scheme; the subject", "no", REQUIRED,
    "required: where it leads", "", EVALUATION, STORY("\\heading(h,level:1){x}\n\n\\link(@){y}"),
    S(SYMBOL, "h") S(STRING, "\"https://example.org\""), REFUSED("\"example.org\""), "*",
    "place, page, frame, story")
ROW("ref", "target", "The id of the place to refer to, or a kind of heading for a running head.",
    "an element's id, `\\title`, or a kind of heading, `\\heading(level: 1)`, for a running "
    "head; the subject",
    "no", REQUIRED, "required: what it names", "", EVALUATION,
    "\\style(for:\\heading,numbering:\"{n}\")\n" STORY("\\heading(h,level:1){x}\n\n\\ref(@)"),
    S(SYMBOL, "h"), REFUSED("\"h\""), "*", "place, page, frame, story, \\heading, \\title")
ROW("ref", "which", "Which of a page's headings a running head shows: its first or its last.",
    "first or last: which of a page's headings of that kind a running head shows; only with a "
    "kind of heading",
    "no", DERIVED, "the last before the page's first", "", EVALUATION,
    "\\artwork(head){\\frame(x:1in,y:0.2in,width:4in,height:0.3in){\\ref(\\heading(level:1),show:"
    "title,which:@)}}\n\\paginate(body,decorations:head){\\heading(level:1){x}}",
    S(SYMBOL, "first"), REFUSED("second"), "first, last", "")
ROW("ref", "from", "The text whose headings a running head shows, by its id.",
    "a paginate's or story's id: whose headings a running head shows; only with a kind of heading",
    "no", DERIVED, "the page's own text", "", EVALUATION,
    "\\artwork(head){\\frame(x:1in,y:0.2in,width:4in,height:0.3in){\\ref(\\heading(level:1),show:"
    "title,from:@)}}\n\\paginate(body,decorations:head){\\heading(level:1){x}}",
    S(SYMBOL, "body"), REFUSED("nowhere"), "", "story")
ROW("figure", "x", "Paints the figure further right without moving anything else.",
    "a signed absolute Length: the figure is painted that far right of where layout places it, "
    "which it does not change",
    "no", DERIVED, "where layout places it", "", EVALUATION, FIGURE_OWN("x"), S(LENGTH, "-2mm"),
    REFUSED("1em", "10%"), "", "number")
ROW("figure", "y", "Paints the figure further down without moving anything else.",
    "a signed absolute Length: the figure is painted that far down from where layout places it, "
    "which it does not change",
    "no", DERIVED, "where layout places it", "", EVALUATION, FIGURE_OWN("y"), S(LENGTH, "-2mm"),
    REFUSED("1em", "10%"), "", "number")
ROW("equation", "anchor", "Where the equation stands: on lines of its own.",
    "`above`, on its own lines where it is written; no other is implemented", "no", WRITTEN,
    "above", "", EVALUATION, STORY("\\equation(anchor:@){a}"), S(SYMBOL, "above"),
    REFUSED("inline", "top"), "above", "")
ROW("equation", "align", "Where the equation stands when it is narrower than its column.",
    "`start`, `center`, `end`, `left`, `right`, `outside` or `inside`: where the equation stands "
    "across its column",
    "its style, then for: \\equation, then the nearest element round it that says a place", WRITTEN,
    "center", "", EVALUATION, STORY("\\equation(align:@){a}"), S(SYMBOL, "start") S(SYMBOL, "left"),
    REFUSED("justify"), "start, center, end, outside, inside, left, right", "")
ROW("equation", "span", "How many of its frame's columns the equation runs across.",
    "`none`, `all` of its frame's columns or 2 or more of them from the first", "no", WRITTEN,
    "none", "", EVALUATION, STORY("\\equation(span:@){a}"),
    S(NONE, "none") S(SYMBOL, "all") S(INTEGER, "2"), REFUSED("1", "some"), "all", "number")
ROW("table", "column-align", "Which side the text of each column's cells keeps to.",
    "a list of one word for each column, or one alone for them all: the words a style's `align` "
    "takes; a cell's own `align`, its style's and its row's come first",
    "no", DERIVED, "as the text around the table", "", EVALUATION,
    STORY("\\table(column-align:@){\\row{a}}"),
    S(SYMBOL, "end") S(SYMBOL, "center-justify") S(LIST, "[right]"),
    REFUSED("[start,end]", "middle", "1pt"),
    "start, justify, center, end, center-justify, end-justify, full-justify, outside, inside, "
    "left, right",
    "list")
ROW("table", "column-widths",
    "The width of each column: a length, a share of the table, or `1fr` for a part of the rest.",
    "a list of one width for each column, or one alone for them all: an absolute Length, a Ratio "
    "of the table's width, or parts of what the others leave, `1fr`",
    "no", DERIVED, "`1fr` for each column", "ratio: the table's width", EVALUATION,
    STORY("\\table(column-widths:@){\\row{a}}"), S(LENGTH, "1in") S(RATIO, "50%") S(LIST, "[1fr]"),
    REFUSED("[1in,1in]", "0in"), "", "number, list")
ROW("table", "footer-rows",
    "How many last rows are its footer, repeated wherever the table goes on.",
    "a whole number up to its rows' count, less its header rows", "no", WRITTEN, "0", "",
    EVALUATION, STORY("\\table(footer-rows:@){\\row{a}\\row{b}}"), S(INTEGER, "1"),
    REFUSED("3", "-1"), "", "number")
ROW("table", "header-style", "The style of the header rows: their text, fill and line.",
    "a declared style's name: the header rows' text, fill and stroke", "no", DERIVED,
    "bold, with a line below", "", EVALUATION,
    "\\style(s,italic:true)\n" STORY("\\table(header-rows:1,header-style:@){\\row{a}\\row{b}}"),
    S(SYMBOL, "s"), REFUSED("t", "1"), "", "style")
ROW("table", "fill", "The paint behind the whole table.",
    "a paint, as a frame's fill: behind the whole table", "its style, then for: \\table", WRITTEN,
    "none", "", EVALUATION, TABLE("fill"),
    S(SYMBOL, "black") S(RECORD, "(r:0,g:0,b:0)") S(COLOR, "#000000") S(NONE, "none"),
    REFUSED("1pt"), "black, white, paper, registration", "colour, gradient")
ROW("table", "stroke", "The line round the whole table, or along the edges it names.",
    "a box's line, as a frame's stroke, or a record of its edges: round the whole table",
    "its style, then for: \\table", DERIVED, "no line", "", EVALUATION, TABLE("stroke"),
    S(SYMBOL, "black") S(COLOR, "#0a0ac8") S(RECORD, "(paint:black,width:2pt)") S(NONE, "none"),
    REFUSED("1pt"), "black, white, paper, registration", "colour, gradient, line, record")
ROW("table", "corner", "How far the table's corners are rounded.",
    "one radius, as a frame's corner, or a record of its corners", "its style, then for: \\table",
    WRITTEN, "0pt", "", EVALUATION, TABLE("corner"), S(LENGTH, "4pt") S(RECORD, "(top-left:4pt)"),
    REFUSED("-1pt"), "", "number, record")
ROW("row", "fill", "The paint behind the row's cells.",
    "a paint, as a frame's fill: behind the row's cells, over the table's",
    "its style, then for: \\row", DERIVED, "the table's `alternate-fill`, or none", "", EVALUATION,
    TABLE_ROW("fill"),
    S(SYMBOL, "black") S(RECORD, "(r:0,g:0,b:0)") S(COLOR, "#000000") S(NONE, "none"),
    REFUSED("1pt"), "black, white, paper, registration", "colour, gradient")
ROW("row", "stroke", "The line round the row, or along the edges it names.",
    "a line, or a record of its edges: `top` and `bottom` across the table, `left` and `right` at "
    "the row's ends",
    "its style, then for: \\row", DERIVED, "none; a line below the last header row", "", EVALUATION,
    TABLE_ROW("stroke"),
    S(SYMBOL, "black") S(COLOR, "#0a0ac8") S(RECORD, "(top:black)") S(NONE, "none"), REFUSED("1pt"),
    "black, white, paper, registration", "colour, gradient, line, record")
ROW("cell", "fill", "The paint behind the cell's text.",
    "a paint, as a frame's fill: behind the cell's text, over its row's",
    "its style, then for: \\cell", WRITTEN, "none", "", EVALUATION, CELL("fill"),
    S(SYMBOL, "black") S(RECORD, "(r:0,g:0,b:0)") S(COLOR, "#000000") S(NONE, "none"),
    REFUSED("1pt"), "black, white, paper, registration", "colour, gradient")
ROW("cell", "stroke", "The line round the cell, or along the edges it names.",
    "a box's line, as a frame's stroke, or a record of its edges: round the cell",
    "its style, then for: \\cell", WRITTEN, "none", "", EVALUATION, CELL("stroke"),
    S(SYMBOL, "black") S(COLOR, "#0a0ac8") S(RECORD, "(paint:black,width:2pt)") S(NONE, "none"),
    REFUSED("1pt"), "black, white, paper, registration", "colour, gradient, line, record")
ROW("cell", "corner", "How far the cell's corners are rounded.",
    "one radius, as a frame's corner, or a record of its corners", "its style, then for: \\cell",
    WRITTEN, "0pt", "", EVALUATION, CELL("corner"), S(LENGTH, "4pt") S(RECORD, "(top-left:4pt)"),
    REFUSED("-1pt"), "", "number, record")
ROW("cell", "inset", "The space between the edges of the cell and its text.",
    "a nonnegative absolute Length, or a record of `top`, `right`, `bottom` and `left`, merging "
    "with the table's `cell-inset`",
    "its style, then for: \\cell", DERIVED, "the table's `cell-inset`", "", EVALUATION,
    CELL("inset"), S(LENGTH, "4pt") S(RECORD, "(top:4pt)"), REFUSED("-1pt"), "", "number, record")
ROW("heading, figure, table", "contents", "Whether `\\contents` lists it.",
    "a Boolean: whether `\\contents` lists it", "no", WRITTEN, "true", "", EVALUATION,
    STORY("\\heading(contents:@){x}"), S(BOOLEAN, "false"), REFUSED("none"), "", "")
ROW("contents", "of", "What it lists: `\\heading`, `\\table`, `\\figure` or one kind of figure.",
    "`\\heading`, `\\table`, `\\figure` or one kind of figure, `\\figure(kind: plate)`, the "
    "subject: what it lists",
    "no", DERIVED, "`\\heading`", "", EVALUATION, STORY("\\contents(@)"), ,
    REFUSED("\\list", "figure"), "", "\\heading, \\figure, \\table")
ROW("contents", "depth", "The deepest level of heading it lists.",
    "a whole number from 1 to 6: the deepest level of heading it lists", "no", WRITTEN, "6", "",
    EVALUATION, STORY("\\contents(depth:@)\n\n\\heading{x}"), S(INTEGER, "2"), REFUSED("0", "7"),
    "", "number")
ROW("contents", "page-numbers", "Whether each entry ends with its page number.",
    "a Boolean: whether each entry ends with its page", "no", WRITTEN, "true", "", EVALUATION,
    STORY("\\contents(page-numbers:@)\n\n\\heading{x}"), S(BOOLEAN, "false"), REFUSED("none"), "",
    "")
#endif
