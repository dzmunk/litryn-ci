# Current grammar

This is the source grammar. [LANGUAGE](LANGUAGE.md) describes its working consumers;
[FRONTEND](FRONTEND.md) describes storage, recovery and incremental implementation.
Parsing and lowering never execute code. There is no source migration or version
sniffing. Malformed bytes remain available for source editing and exact export.

## The root

The file root holds declarations, definitions, imports, one `\lua` setup, whitespace,
comments and the preamble ([AUTHORING](AUTHORING.md#the-root)). The grammar parses any bytes
losslessly into one internal root Content node, and this page's prose rules apply there
too, so nothing is lost and an unsupported document stays editable. Admission decides
afterwards: root text, a bare Content group or a call with no receiver is refused at its
own bytes, from the node alone, without running anything.

## Prose and Content

Braces delimit a command's body (Content, or the brace-literal body of `\verb` and
`\verbatim`) and a prose script's text; inside maths they are TeX groups. In text, a `{` that
none of these takes opens no group of its own (LANGUAGE_12 §2): `a {b} c` is the
located syntax problem `BARE_GROUP`, at the whole group, which stays parsed for recovery with
its bytes kept; `\{` and `\}` write braces. Code (the root and visual bodies) admits no
text, and its readers locate a group there ([the root](#the-root)). Blank physical lines
separate paragraphs; soft line endings and horizontal whitespace normalize for
presentation without changing source. LF, CRLF and CR are preserved. An initial
UTF-8 BOM is preamble, not visible content. Interior U+FEFF remains data.

Backslash followed by an ASCII letter starts a command. `\(` opens inline maths
(below). Backslash followed by other ASCII punctuation is a literal punctuation escape,
including `\\`, `\{`, `\}`, `\_` and `\$`, except `\-`: a discretionary hyphen (U+00AD, a
break the line breaker offers whether or not the paragraph hyphenates, shown as a hyphen
only where a line ends there; a word holding one breaks only there). `\--` writes two
hyphens: the escape `\-` followed by a hyphen is the first of them, and the pair never opens
a comment, so a line of text may begin `\-- `. Other pairs and a trailing backslash receive
diagnostics.

**Inline maths.** `\(` … `\)` holds TeX maths notation as exact bytes: `\(a^2 + b^2 =
c^2\)`. Its payload is read in backslash pairs, so `\\` never closes it, and braces nest
inside it; it ends at the first unpaired `\)` and may span soft line endings. Unterminated
maths stops before a blank line, end of input or an unmatched `}`, so it never swallows its
enclosing body, and receives `UNTERMINATED_MATH`. Comments and commands are data inside
it. Lowering makes it one MATH leaf whose payload is read as TeX notation where it is set
([LANGUAGE](LANGUAGE.md#maths)).

**Table cells.** Directly in a `\row`'s body (its one braced body, decided from the built-in
name and position only, never from declarations), a `|` is a `CELL_SEPARATOR` node that ends
the cell's paragraph: `\row{a | b | c}` holds three cells. The rest of a row's line after its
opening brace or a `|` is trivia, not a blank line, so a row may spread over lines; a real blank
line in a row's body is a lowering error (a cell of paragraphs is written `\cell{…}`). Inside
`\cell{…}`, nested braces, formatting bodies, option lists and every other body a `|` is text,
and `\|` writes a `|` anywhere. Incremental reparse restarts from checkpoints that hold this
state, as they hold whether text is code.

**Scripts.** `^{…}` and `_{…}` make a superscript or subscript of their braced text:
`1^{st}`, `H_{2}O`. Each is a fixed wrapper as `\strong{…}` is: one header token `^{` or
`_{`, its inline children, its `}`. A `^` or `_` not directly followed by `{` is ordinary
text, so `field_notes.txt` and `H_2O` stay as written; `\^` and `\_` escape the marker. A `{`
after a script's `}` is no second input but a bare group (`BARE_GROUP`). How scripts are set is in
[LANGUAGE](LANGUAGE.md#scripts-in-prose).

Equals, list-like prefixes, greater-than signs, stars, tildes, backticks and dollars
have no structural, formatting, code or math meaning. Besides inline maths, the only
opaque literal form is a [literal group](#literal-groups) at a command input or value. In their surrounding
text, commands, braces, escapes and comments obey this same grammar. Quotes in prose do not protect comments or braces. Formatting
uses `\strong{...}`, `\emph{...}` and `\format(...){...}`.

`\space` is an explicit space, `\newline` a forced line break, and
`\blankline` a persistent empty paragraph. A command's options are omitted, never written
empty: `\name()` is diagnosed (`EMPTY_OPTIONS`); `{}` ends a name before text.
[WHITESPACE](WHITESPACE.md) owns their display and editing contracts.

## Commands and attachment

Names are case-sensitive ASCII letters, digits and hyphens, beginning with a letter; a hyphen
continues a name only when a letter or digit follows it (LANGUAGE_12 §12, "Tokens"). Qualified
names join segments with adjacent dots. So `\a--b` is the command `\a` followed by prose `--b`,
`\a-` is `\a` followed by a hyphen, and `\my_note` is `\my` followed by the text `_note`; an
underscore is never part of a name. The registry never changes parsing, so `\house.note` is one qualified generic call;
[a `\use` declaration](LANGUAGE.md#project-local-libraries) gives two segments their meaning.

```ebnf
command = "\\", qualified-name, arguments?, input? ;  (* parts directly adjacent *)
input = content | literal ;
content = "{", authored-body, "}" ;
literal = "[", level, "[", payload, "]", level, "]" ;  (* both levels equal *)
level = "="* ;
authored-body = (prose | command | script | maths | escape | comment | whitespace)* ;
script = ("^" | "_"), content ;
maths = "\\(", payload, "\\)" ;  (* payload read in backslash pairs, braces nested *)
arguments = "(", T, (argument, (T, ",", T, argument)*, (T, ",")?)?, T, ")" ;
argument = binding | value ;
binding = name, T, ":", T, value ;
```

`T` is spaces, tabs, physical newlines and comments. Opened arguments can contain
blank lines, so long declarations wrap inside `(...)`.

Arguments and inputs attach only when directly adjacent: `\name(`, `)` to `{` or a
literal opener, and one input to the next. Whitespace, a newline or a comment ends the command, and
what follows belongs to the surrounding flow. So `A\newline (Aside)` and
`A\newline{}(Aside)` keep the parenthesized text as prose, and in `\strong{A} {B}` the braced
text is a bare group (`BARE_GROUP`). A compact command needs its input, so `\strong {x}` is
diagnosed as missing `{` and `{x}` as a bare group.

One options list precedes at most one body, a braced group or a literal group
(LANGUAGE_12 §12); anything after the body is text, so in `\pair{A}{B}` the `{B}` is a bare
group of the surrounding text (`BARE_GROUP`). An option value is never text in braces:
`\pair(label: {Caption}){A}` is diagnosed (`CONTENT_VALUE`), and `[[…]]` writes literal
text. No unbraced word attaches. Parentheses after Content are prose. The registry never
changes parsing or attachment. Fixed presentation commands require exactly one
Content input. A command that takes no body may be followed by an empty `{}`, which means
nothing and only ends its name (`\newline{}word`, `\ref(wall){}s`; LANGUAGE_12 §12). The parser
reads it so after the reserved text commands that take none, the spacing atoms, `\document`,
`\page-number`, `\page-count`, `\ref`, `\contents` and `\endnotes`; a nonempty body after one
stays in the invalid owner and is diagnosed (`CONTENT_COUNT`). A declaration or page-tree call
that takes no body (`\style`, `\let`, `\font`, `\include`, `\image`, `\rectangle`, `\line`,
`\move`, a drawn declared outline) and a `\command` that takes none drop an empty `{}` where they
are read, since a declaration may reuse those names. A call written as an option value takes no
body from an empty `{}`, which stays a token of the call: `fill: \tint(rust, amount: 40%){}`,
`for: \heading(level: 2){}` and `decorations: [\folio{}]` read as without it (an artwork's
`\body` then shows nothing, as it did for the empty body), decided by the
parser where it reads the value. The exceptions are the value calls whose body is what they
describe, `\group`, `\path`, `\union`, `\intersect` and `\subtract`, for which `{}` is an empty
body their reader judges (`mask: \group{}` is an empty mask), and `\lua`, whose body is Lua.
Everything else after a call (`\tint(rust){x}`) is still its body, refused where it is read.
A declared string or number written as a command (`\edition{}`) is not built yet, with or
without the `{}`.

The context-independent native catalog (`src/command_names.h`) is `document`, `strong`, `emph`,
`strike`, `underline`, `color`, `nobreak`, `format`, `block`, `quote`, `heading`, `verb`,
`verbatim`, `equation`, `link`, `ref`, `page-number`, `page-count`, `list`, `item`, `figure`, `table`, `row`,
`cell`, `caption`, `contents`, `footnote`, `endnote`, `endnotes`, `newline`, `space`, `blankline`,
`command`, `use`, `include` and `lua`. `document` and `blankline` have block
placement; presentation wrappers preserve paragraph flow through their braces. `footnote` and
`endnote` stand inside their paragraph like a presentation wrapper, but their body is parsed as
an item's is, with paragraphs of its own: a blank line inside it separates the note's paragraphs,
never the paragraph around its mark.
`heading` parses like `format` (one options list and one Content body); lowering
requires it to stand alone on its physical line(s) in story Content
([LANGUAGE](LANGUAGE.md#native-headings)). `verb` and `verbatim` take one literal body,
braced or a [literal group](#literal-groups). `verbatim`, `list`, `figure` and `table` may stand
anywhere in a paragraph's text, within a line as on lines of their own: the parser reads a block
command on lines of its own as a standalone construct between paragraphs and one within a line
as a construct of its paragraph, and lowering admits both, so where a line breaks never decides
what a block means (LANGUAGE_12 P9; [LANGUAGE](LANGUAGE.md#blocks-inside-a-paragraph)). Inside a
formatting command none of them is admitted. Generic calls, `command` and Lua have contextual
placement. The body of `command`, like that of `lua`, is Lua, read with Lua's own rules. Unregistered names have no native meaning; reached unregistered calls
produce the ordinary unresolved-command outcome. Reserved names cannot be
declared or implemented.

At the root, the native collector admits only the declarations specified in
[AUTHORING](AUTHORING.md#the-root). They use the same command/argument/Content syntax; no
token or attachment rule depends on them.
The [page tree](AUTHORING.md#the-page-tree) bodies of `page`, `spread`, `group` and `artwork` admit
only `frame`, `image`, the drawn shapes, `group` and artwork uses, per the owner's rules; a `paginate`
body is its text, ordinary Content; in an `artwork` body a `frame` holds its own text; sibling order is paint order. These are collector rules, not syntax: the bodies parse as
ordinary Content, including the inline paragraph envelope and whitespace between siblings.
Ordinary prose inside those groups refuses at its own bytes. Paginate and story Content retains normal formatting and registered calls.

## Literal groups

A literal group is `[` + N `=` + `[` … `]` + N `=` + `]` with N ≥ 0. It is
recognized only where a Content input may attach (directly adjacent, including the
compact formatting commands: `\strong[[x]]`) and where a value may start. Bare `[[`
in prose, and a lone `[` anywhere, remain ordinary text. Recognition never depends on
registration.

The payload is the exact bytes before the first closer of the same level. Commands,
comments (including line-start `--`), braces, backslashes, quotes and other-level
brackets are data inside it: `\x[=[a ]] b]=]` has payload `a ]] b`. When a line ending
immediately follows the opener, that line ending and one immediately before the
closer belong to the delimiters, so

```text
\x[[
line one

line two
]]
```

has the payload `line one`, LF, LF, `line two`. An unterminated group owns through EOF
and receives an `UNTERMINATED_LITERAL` diagnostic at its opener.

**Literal braced bodies.** After `\verb`, `\verbatim` and `\equation` (and their options),
a `{` opens a literal body instead of Content: braces only nest, and commands, comments,
backslashes and quotes inside are data. It closes at the matching `}`; the same opener and
closer line-ending rule as above applies, and an unterminated body owns through EOF with
`UNTERMINATED_LITERAL`. Recognition depends only on these built-in names. Text whose
braces do not balance uses a literal group: `\verb[[a } b]]`.

As a command input the group is Content holding one Text with one verbatim fragment;
as a value it is a String with no escape processing. `\lua` takes only a braced chunk.
How the payload's whitespace displays is decided by the receiving command
([WHITESPACE](WHITESPACE.md#literal-groups)); the bytes never change.

## Values

```ebnf
value = string | boolean | sentinel | symbol | content | literal | record | list
      | quantity-expression | command ;
boolean = "true" | "false" ;
sentinel = "none" ;
symbol = qualified-name ;
record = "(", T, ")"
       | "(", T, binding, (T, ",", T, binding)*, (T, ",")?, T, ")" ;
list = "[", T, (value, (T, ",", T, value)*, (T, ",")?)?, T, "]" ;  (* not "[[" or "[=" *)
sum = product, (T, ("+" | "-"), T, product)* ;
product = unary, (T, ("*" | "/"), T, unary)* ;
unary = ("+" | "-"), T, unary | number | symbol | command | "(", T, sum, T, ")" ;
quantity-expression = sum ;
```

Numbers are plain decimals: leading digits, an optional fraction with digits, and an optional
contiguous unit or `%` suffix. There are no exponents: `1e3` is the number 1 in the unknown
unit `e3`. Adjacent signs are literal
spelling; separated signs are unary operations. `.5` and `1.` are invalid; use
`0.5` and `1.0`. Arithmetic has conventional precedence. A name in arithmetic is an operand
a [shared value](QUANTITIES.md#shared-values) must supply; a lone name stays a Symbol value,
which the receiving field reads as its schema says. A call is an operand too: in
`\\gutter(2) + 1mm` a [value function](COMMANDS.md#declarations) supplies it, and a lone call
stays a call value. A binary `+` or `-` needs a space (or line break) on each side
(LANGUAGE_12 §2 and §12, "Values"): `1+2`, `a -b`, `5mm-2mm` and `a- 2` are each the located
syntax problem `OPERATOR_SPACING` at the operator, its bytes kept; a leading `-` or `+` is a sign
written against its number (`-5mm`, `3 - -2`). Names hold `-`, so `width-margin` is one name. Option lists are code, so `3 -- note` is the
number 3 followed by a comment. The exact runtime and supported units
are specified in [QUANTITIES](QUANTITIES.md).

`[a, b]` is a list (a Sequence value), `[one]` a one-element list and `[]` the empty list.
`()` is the empty Record and `(1 + 2)` numeric grouping; a parenthesised value list such as
`(a, b)` or `(one)` is invalid. `[[` and `[=` at a value start always open a
[literal group](#literal-groups), so a list whose first element is a list is written with a
space: `[ [1, 2], [3] ]`. Complete qualified names are
recognized before scalar keywords: `true.value` is a Symbol. Bindings use one
colon; `:=` has an invalid value start. Duplicate names and ordering mistakes are
preserved for consumer diagnostics. A command call may stand where a value goes, so
`fill: \linear-gradient([a, b], angle: 90deg)` and `for: \heading(level: 2)` parse as calls;
each receiving option decides which calls it admits. A bare name followed by arguments,
such as `asset("x")`, is invalid value syntax.

Quoted values use double quotes and cannot contain unescaped physical newlines,
ASCII controls or invalid UTF-8. Escapes are `\"`, `\\`, `\n`, `\t`
and `\u{HEX}` with one to six digits naming a Unicode scalar; any other character is written
with `\u{…}`. Invalid spelling is
retained with diagnostics. Strings have no interpolation. Syntax does not certify
admission: each current native schema validates value type, range and context.

## Comments and Lua

Where a comment may open depends on whether the bytes are code or text. **Code** is
the file root, every option list `(…)`, and the bodies of the visual and declaration
owners `\page`, `\spread`, `\group`, `\artwork`, `\list` (between its items) and
`\table`. Every
other body, including a `\paginate`'s text, and formatting bodies such as `\strong{…}`, is **text**. The
choice depends only on these built-in names and position, never on declarations. In
code, `--` opens a comment anywhere on a line, so a declaration can carry a note after
it: `\let(ink: …)   -- CMYK black`. In text, `--` opens a comment only as the first text
of a physical line after optional spaces/tabs (at the source start, after the BOM
preamble, or after LF, CR or CRLF) and only when a space, tab, line ending or end of input
follows; `--note` at the start of a text line, `Run tool --help` and `A -- B` are prose.
Every comment ends with its line, excluding the line ending: there are no long comments
(LANGUAGE_12 §2, "Comments, as in Lua", gives line comments only). So in code `--[[` opens
a line comment like any other `--`, and in text a line beginning `--[[` is prose, as `--`
is not followed by a space. Comments contribute no guessed space. Quoted values and Lua islands have
their own lexical ownership (Lua `--` comments are Lua's). Slash spellings are
ordinary prose. Edits never change whether retained text opens a comment: a
planner that would move a `--` to or from a line prefix refuses.

Exact `\lua{...}` owns an opaque Lua chunk. Other argument shapes
are diagnosed. Qualified `\package.lua` is generic. Extra attached groups are
ordinary Content recovery, not additional Lua chunks.

The non-executing boundary scanner conservatively retains Lua-owned bytes: normal-state table braces nest; single
and double strings, escaped physical newlines, `\z`, short comments and exact-level
long strings/comments protect their contents. Only a normal-state zero-depth `}`
closes the island. A BOM and initial `#` line are recognized only at payload start.
Function/end keywords do not balance braces; `//` is not a Lua comment.
Unclosed long regions and tables own through EOF. An unescaped newline in a short
string diagnoses the string and resumes boundary scanning. Balanced boundaries
are not evaluation admission. The common [Lua 5.1 contract](LUA_RUNTIME.md)
refuses extensions and script preambles without rewriting their source. No interpreter is used by the scanner.

## Recovery

Frames retain actual delimiters and context. A missing value at a comma or owner
closer creates zero-width metadata without consuming that synchronizer. Ancestor
closers unwind incomplete frames; unrelated closers become error leaves. Safe
line-start commands and sibling bindings can recover unfinished structural values.
Valid values may span blank lines. Recovery never escapes a comment or Lua-owned
payload. EOF creates missing syntax metadata, never new source bytes.

Each step consumes input, ends a frame or changes recovery state. Nesting and
allocation bounds are explicit. Canonical leaves cover every source byte exactly
once; the independent token ledger retains its own byte coverage. Syntax errors
publish an error-bearing tree; operational failure preserves the previous tree.
