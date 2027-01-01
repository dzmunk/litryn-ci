/* A first text in an empty body: on a line of its own in a `\paginate` and in a body written over
 * several lines, inline in one written on a line. */
#define PAGES(x) "\\paginate(text){" x "}\n"
{PAGES("<>"), "Typed words", PAGES("\nTyped words\n")},
    {PAGES("<>"), "Typed words" ENTER "Next", PAGES("\nTyped words\n\nNext\n")},
    {PAGES("\n<>\n"), "Typed", PAGES("\nTyped\n")},
    {PAGES("\n<>\n"), "Typed" ENTER "Next" ENTER ENTER "Last",
     PAGES("\nTyped\n\nNext\n\n\\blankline\n\nLast\n")},
    {PAGES("<>\n"), "Typed", PAGES("\nTyped\n")},
    {PAGES("\n\n<>\n\n"), "Typed", PAGES("\nTyped\n\n\n")},
    {PAGES("<>"), ENTER "Next", PAGES("\n\\blankline\n\nNext\n")},
    {PAGES("<>"), ENTER ENTER "Next", PAGES("\n\\blankline\n\n\\blankline\n\nNext\n")},
    {PAGES("\n<>\n"), "ab" BACKSPACE BACKSPACE, PAGES("")},
    {PAGES("\n<>\n"), "ab" BACKSPACE BACKSPACE "Typed", PAGES("\nTyped\n")},
    {PAGES("\nTyped<>\n"), BACKSPACE BACKSPACE BACKSPACE BACKSPACE BACKSPACE "ab", PAGES("\nab\n")},
    {"\\paginate(text){\r\n<>\r\n}\r\n", "Typed" ENTER "Next",
     "\\paginate(text){\r\nTyped\r\n\r\nNext\r\n}\r\n"},
    {"\\paginate(text){<>}\r\n", "Typed" ENTER "Next",
     "\\paginate(text){\r\nTyped\r\n\r\nNext\r\n}\r\n"},
    {"\\paginate(text){<>}\r", "Typed" ENTER "Next", "\\paginate(text){\rTyped\r\rNext\r}\r"},
    {"\\paginate(text){<>}", "Typed", "\\paginate(text){\nTyped\n}"},
    {PAGES("A\\footnote{<>}"), "Note", PAGES("A\\footnote{Note}")},
    {PAGES("\\table{\\row{\\cell{<>} | B}}"), "Cell", PAGES("\\table{\\row{\\cell{Cell} | B}}")},
#define FRAME(x) "\\page(p){\n  \\frame(f, x: 1in, y: 1in, width: 3in, height: 3in){" x "}\n}\n"
    {FRAME("<>"), "Text", FRAME("Text")},
    {FRAME("\n<>\n  "), "Text" ENTER "Next", FRAME("\nText\n\nNext\n  ")},
    {FRAME("\n  <>"), "Text", FRAME("\nText\n  ")},
    {FRAME("\n    Text<>\n  "), ENTER "Next", FRAME("\n    Text\n\n    Next\n  ")},
#undef FRAME
#define STORY(x) \
    "\\story(s, through: f){" x \
    "}\n\\page(p){\n  \\frame(f, x: 1in, y: 1in, width: 3in, height: 3in)\n}\n"
    {STORY("<>"), "Text", STORY("Text")}, {STORY("\n<>\n"), "Text", STORY("\nText\n")},
#undef STORY
#define SHAPE "\\ellipse(anchor: free, x: 1in, y: 1in, width: 2in, height: 1in)"
    /* A text holding only shapes that take no room is empty after the last: its first text stands
     * on the line after them, and goes as it came. */
    {PAGES("\n" SHAPE "<>\n"), "Typed", PAGES("\n" SHAPE "\nTyped\n")},
    {PAGES("\n" SHAPE "\n" SHAPE "<>\n"), "Typed", PAGES("\n" SHAPE "\n" SHAPE "\nTyped\n")},
    {PAGES("\n" SHAPE "\n\n" SHAPE "<>\n\n"), "Typed", PAGES("\n" SHAPE "\n\n" SHAPE "\nTyped\n")},
    {PAGES(SHAPE SHAPE "<>"), "Typed", PAGES(SHAPE SHAPE "\nTyped\n")},
    {PAGES("\n" SHAPE "<>\n"), ENTER "Next", PAGES("\n" SHAPE "\n\\blankline\n\nNext\n")},
    {PAGES("\n" SHAPE "<>\n"), "ab" BACKSPACE BACKSPACE, PAGES("\n" SHAPE "\n")},
    {PAGES("\n" SHAPE "<>\n"), "ab" BACKSPACE BACKSPACE "Typed", PAGES("\n" SHAPE "\nTyped\n")},
    {PAGES(SHAPE "ab<>"), BACKSPACE BACKSPACE, PAGES(SHAPE)},
#undef SHAPE
    /* Enter in an empty heading writes beside it, not in it. */
    {PAGES("One\n\n\\heading(level: 2){<>}"), ENTER,
     PAGES("One\n\n\\heading(level: 2){}\n\n\\blankline")},
    {PAGES("\n\\heading{<>}\n"), ENTER "Next", PAGES("\n\\heading{}\n\nNext\n")},
    /* Lists: each item on a line of its own, two spaces deeper than its list. */
    {PAGES("\n<<One\n\nTwo\n\nThree>>\n"), LIST,
     PAGES("\n\\list{\n  \\item{One}\n  \\item{Two}\n  \\item{Three}\n}\n")},
    {PAGES("\nBefore\n\nO<>ne\n\nAfter\n"), NUMBERED,
     PAGES("\nBefore\n\n\\list(kind: numbered){\n  \\item{One}\n}\n\nAfter\n")},
    {PAGES("<<One\n\nTwo>>"), LIST, PAGES("\\list{\n  \\item{One}\n  \\item{Two}\n}")},
    {PAGES("\n<<One\n\nTwo>>\n"), LIST LIST, PAGES("\nOne\n\nTwo\n")},
    {"\\paginate(text){\r\n<<One\r\n\r\nTwo>>\r\n}\r\n", LIST,
     "\\paginate(text){\r\n\\list{\r\n  \\item{One}\r\n  \\item{Two}\r\n}\r\n}\r\n"},
    {"\\paginate(text){\r<<One\r\rTwo>>\r}\r", LIST,
     "\\paginate(text){\r\\list{\r  \\item{One}\r  \\item{Two}\r}\r}\r"},
    {"\\page(p){\n  \\frame(f, x: 1in, y: 1in, width: 3in, height: 3in){\n    <<One\n\n    Two>>\n "
     " }\n}\n",
     LIST,
     "\\page(p){\n  \\frame(f, x: 1in, y: 1in, width: 3in, height: 3in){\n    \\list{\n      "
     "\\item{One}\n      \\item{Two}\n    }\n  }\n}\n"},
    /* Items added to a list stand as those written in it do. */
    {PAGES("\n\\list{\n\\item{A}\n}\n\n<<One\n\nTwo>>\n"), LIST,
     PAGES("\n\\list{\n\\item{A}\n\\item{One}\n\\item{Two}\n}\n")},
    {PAGES("\n<<One>>\n\n\\list{\n    \\item{A}\n}\n"), LIST,
     PAGES("\n\\list{\n    \\item{One}\n    \\item{A}\n}\n")},
    /* Enter in an item writes the next as the item stands. */
    {PAGES("\n\\list{\n  \\item{One<>}\n}\n"), ENTER "Two",
     PAGES("\n\\list{\n  \\item{One}\n  \\item{Two}\n}\n")},
/* A list that closes before an item and opens again after it is written as it was, both parts,
 * and joined again gives the bytes back. */
#define LISTED(x) PAGES("\n\\list{\n  \\item{One" x "}\n}\n")
#define NEXT "}\n  \\item{"
    {LISTED(NEXT "<>" NEXT "Two"), ENTER "x",
     PAGES("\n\\list{\n  \\item{One}\n}\n\nx\n\n\\list{\n  \\item{Two}\n}\n")},
    {LISTED(NEXT "<>x" NEXT "Two"), BACKSPACE,
     PAGES("\n\\list{\n  \\item{One}\n}\n\nx\n\n\\list{\n  \\item{Two}\n}\n")},
    {LISTED(NEXT "<>x" NEXT "Two"), BACKSPACE BACKSPACE, LISTED("x" NEXT "Two")},
    {LISTED(NEXT "<>" NEXT "Two"), ENTER BACKSPACE, LISTED(NEXT "Two")},
    {LISTED("<>" NEXT "Two"), ENTER ENTER BACKSPACE, LISTED(NEXT "Two")},
    {LISTED("<>" NEXT "Two"), ENTER ENTER "x" ENTER "y",
     PAGES("\n\\list{\n  \\item{One}\n}\n\nx\n\ny\n\n\\list{\n  \\item{Two}\n}\n")},
    {LISTED("<>"), ENTER ENTER "x", PAGES("\n\\list{\n  \\item{One}\n}\n\nx\n")},
    {LISTED(NEXT "<>x"), BACKSPACE, PAGES("\n\\list{\n  \\item{One}\n}\n\nx\n")},
    {PAGES("\nx<>\n\n\\list{\n  \\item{One}\n  \\item{Two}\n}\n"), DELETE,
     PAGES("\nxOne\n\n\\list{\n  \\item{Two}\n}\n")},
    {PAGES("\n\\list{\\item{One}\n\\item{<>x}\n\\item{Two}}\n"), BACKSPACE,
     PAGES("\n\\list{\\item{One}}\n\nx\n\n\\list{\\item{Two}}\n")},
    {PAGES("\n\\list{ \\item{One} \\item{<>x} \\item{Two} }\n"), BACKSPACE,
     PAGES("\n\\list{ \\item{One} }\n\nx\n\n\\list{ \\item{Two} }\n")},
#undef NEXT
#undef LISTED
    /* The caret stays on its text's side of the braces written at it. */
    {PAGES("\nOne<>\n"), LIST ENTER "Two", PAGES("\n\\list{\n  \\item{One}\n  \\item{Two}\n}\n")},
    {PAGES("\n<>One\n"), LIST "x", PAGES("\n\\list{\n  \\item{xOne}\n}\n")},
    {PAGES("\nOne<>\n"), QUOTE "x", PAGES("\n\\quote{Onex}\n")},
    {PAGES("\n<>One\n"), QUOTE "x", PAGES("\n\\quote{xOne}\n")},
    /* A comment keeps its line. */
    {PAGES("\n<<One\n\n-- note\nTwo>>\n"), LIST,
     PAGES("\n\\list{\n  \\item{One}\n\n-- note\n  \\item{Two}\n}\n")},
    {PAGES("\n<<One\n\n-- note\nTwo>>\n"), LIST LIST, PAGES("\nOne\n\n-- note\nTwo\n")},
    {PAGES("\n<<One\n-- note\n\nTwo>>\n"), LIST LIST, PAGES("\nOne\n\n-- note\nTwo\n")},
    {PAGES("\n\\list{\n  \\item{<<One>>}\n  -- note\n}\n\nAfter\n"), LIST,
     PAGES("\nOne\n-- note\n\nAfter\n")},
    /* Options: spaced after a colon and a comma, or as the list they join is; taken away, the bytes
     * before. */
    {PAGES("\nO<>ne\n"), LEADING, PAGES("\n\\block(leading: 2.4em){One}\n")},
    {PAGES("\nO<>ne\n"), RED, PAGES("\n\\block(color: (r: 200, g: 0, b: 0)){One}\n")},
#define BLOCK(x) PAGES("\n\\block" x "\n")
    {BLOCK("(align: end){O<>ne}"), LEADING, BLOCK("(align: end, leading: 2.4em){One}")},
    {BLOCK("(align:end){O<>ne}"), LEADING, BLOCK("(align:end,leading:2.4em){One}")},
    {BLOCK("(align:end){O<>ne}"), RED, BLOCK("(align:end,color:(r:200,g:0,b:0)){One}")},
    {BLOCK("(align: end){O<>ne}"), LEADING RED,
     BLOCK("(align: end, leading: 2.4em, color: (r: 200, g: 0, b: 0)){One}")},
    {BLOCK("(italic: true){O<>ne}"), LEADING NO_LEADING, BLOCK("(italic: true){One}")},
    {BLOCK("(italic:true){O<>ne}"), LEADING RED NO_LEADING NO_RED, BLOCK("(italic:true){One}")},
    {BLOCK("(\n  align: end\n){O<>ne}"), LEADING,
     BLOCK("(\n  align: end,\n  leading: 2.4em\n){One}")},
    {BLOCK("(\n  italic: true\n){O<>ne}"), LEADING NO_LEADING, BLOCK("(\n  italic: true\n){One}")},
    /* Left with its alignment alone, it is written as the short form. */
    {BLOCK("(align: end){O<>ne}"), LEADING NO_LEADING, PAGES("\n\\align(end){One}\n")},
    {PAGES("\n\\align(end){O<>ne}\n"), LEADING, BLOCK("(align: end, leading: 2.4em){One}")},
    {PAGES("\n\\align(end){O<>ne}\n"), LEADING NO_LEADING, PAGES("\n\\align(end){One}\n")},
    {BLOCK("(\n  align: end, -- last\n){O<>ne}"), LEADING RED,
     BLOCK("(\n  align: end,\n  leading: 2.4em,\n  color: (r: 200, g: 0, b: 0), -- last\n){One}")},
#undef BLOCK
    /* A \\block goes with its last option, and what it stood round is as it was. */
    {PAGES("\nO<>ne\n"), LEADING NO_LEADING, PAGES("\nOne\n")},
    {PAGES("\nO<>ne\n"), LEADING RED NO_LEADING NO_RED, PAGES("\nOne\n")},
    {PAGES("\nOne\n\nT<>wo\n\nThree\n"), RED NO_RED, PAGES("\nOne\n\nTwo\n\nThree\n")},
    {PAGES("O<>ne"), LEADING NO_LEADING, PAGES("One")},
    /* What stands beside the text on its line stays outside: its indentation, an object placed
     * free. */
    {PAGES("\n    O<>ne\n  "), LEADING, PAGES("\n    \\block(leading: 2.4em){One}\n  ")},
    {PAGES("\n    O<>ne\n  "), LEADING NO_LEADING, PAGES("\n    One\n  ")},
    {PAGES("\nOne<>\n"), " " LEADING "x", PAGES("\n\\block(leading: 2.4em){One x}\n")},
    {PAGES("\nOne<>\n"), " " LIST "x", PAGES("\n\\list{\n  \\item{One x}\n}\n")},
    {PAGES("\nOne<>\n"), " " QUOTE "x", PAGES("\n\\quote{One x}\n")},
#define SHAPE "\\ellipse(anchor: free, x: 1in, y: 1in, width: 2in, height: 1in)"
    {PAGES("\n" SHAPE "\nO<>ne\n"), LEADING, PAGES("\n" SHAPE "\n\\block(leading: 2.4em){One}\n")},
    {PAGES("\n" SHAPE "\nO<>ne\n"), LEADING NO_LEADING, PAGES("\n" SHAPE "\nOne\n")},
    {PAGES(SHAPE "O<>ne"), LEADING, PAGES(SHAPE "\\block(leading: 2.4em){One}")},
    {PAGES("\nOne\n\n" SHAPE "\nT<>wo\n"), LIST LIST, PAGES("\nOne\n\n" SHAPE "\nTwo\n")},
    {PAGES("\n" SHAPE "\n<>\\blankline\n"), "x", PAGES("\n" SHAPE "\nx\n")},
    {PAGES("\nOne\n\n" SHAPE "\n<>\\blankline\n"), "x", PAGES("\nOne\n\n" SHAPE "\nx\n")},
#undef SHAPE
#define LEAD(x) "\\style(lead, italic: true)\n" PAGES("\n" x "\n")
    {LEAD("O<>ne"), STYLE, LEAD("\\block(lead){One}")},
    {LEAD("\\heading{O<>ne}"), STYLE, LEAD("\\heading(style: lead){One}")},
    {LEAD("\\heading(one){O<>ne}"), STYLE, LEAD("\\heading(one, style: lead){One}")},
    {LEAD("\\heading(one, align: end){O<>ne}"), STYLE,
     LEAD("\\heading(one, style: lead, align: end){One}")},
    {LEAD("\\heading(one,align:end){O<>ne}"), STYLE,
     LEAD("\\heading(one,style:lead,align:end){One}")},
    {LEAD("\\block(align: end){O<>ne}"), STYLE, LEAD("\\block(lead, align: end){One}")},
    {LEAD("\\block(align:end){O<>ne}"), STYLE, LEAD("\\block(lead,align:end){One}")},
    {LEAD("\\block(\n  align: end\n){O<>ne}"), STYLE,
     LEAD("\\block(\n  lead,\n  align: end\n){One}")},
    {LEAD("\\list{\n  \\item(\n    align: end\n  ){O<>ne}\n}"), STYLE,
     LEAD("\\list{\n  \\item(\n    style: lead,\n    align: end\n  ){One}\n}")},
#undef LEAD
