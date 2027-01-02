# Frontend

The frontend turns the exact bytes of a [Source](EDITING.md#source-and-journal) into a token ledger, a concrete
syntax tree and the authored model, in full and incrementally. [LANGUAGE](LANGUAGE.md) says what
the language means; this document owns its exact tokens, the grammar, the syntax tree, the
authored model and its storage, and their incremental replacement. Lexing, parsing and lowering
never execute Lua, never ask what is declared, never migrate or sniff a version and never
rewrite Source: malformed bytes stay available for source editing and exact export. Full lexing,
full parsing and full lowering are the independent oracles of every incremental path.

## Lexer

### Scope and coverage

The lexer classifies byte forms over `litryn_source`. Tokens are source ranges with lexical
metadata, not document nodes, identities, graphemes or anchors; the lexer assigns no heading,
emphasis, list, maths, argument-list or code meaning and executes nothing.

For a source of length N every token has positive length, the first starts at zero, each ends
where the next starts and the last ends at N. Empty input has zero tokens; there is no synthetic
EOF token. Whitespace, newlines, malformed forms, comments and spelling are all retained, and the
matching source's bytes over the token ranges reproduce the original exactly: no byte is lost,
duplicated, inserted, repaired, normalised or decoded. Storage and lexing accept arbitrary bytes;
ASCII syntax is recognised without validating UTF-8, and otherwise unclassified bytes (BOM, NUL,
invalid or high bytes, incomplete UTF-8) remain text. Ranges are `size_t` byte offsets and
lengths, matching the source API and wasm32's limits; they are not scalar, UTF-16, grapheme or
caret indices.

### Public API and ownership

`include/litryn/lexer.h` declares an opaque `litryn_token_stream` and a plain C `litryn_token`
value. The stream owns immutable token blocks and snapshot-local views through its explicit
allocator, whose context is borrowed until destruction. Callers cannot reach capacities, backing
pointers, block identity or scanner state.

| API | Behaviour |
| --- | --- |
| `litryn_token_stream_create` | Create an unlexed stream with an explicit allocator; failure preserves output. |
| `litryn_token_stream_destroy` | Release ownership; NULL is safe. |
| `litryn_token_stream_lex` | Lex the whole source at an explicit expected revision, then atomically replace the previous stream. |
| `litryn_token_stream_update` | Replace a stream at revision R from an exact committed R to R+1 transition ([incremental lexing](#incremental-lexing)). |
| `litryn_token_stream_count` | Number of tokens; zero for NULL. |
| `litryn_token_stream_get` | Copy one token by index; an invalid request preserves output. |
| `litryn_token_stream_source_revision` | Revision represented; zero for NULL or unlexed. |
| `litryn_token_stream_source_length` | Byte length represented; zero for NULL, unlexed or empty. |
| `litryn_token_kind_name` | Immutable static diagnostic name, including for unknown kinds. |

A token reports its kind, absolute byte start, byte length and a punctuation byte (zero for other
kinds), so a delimiter is identified without rereading source. Private immutable blocks store
kind, width and punctuation without absolute starts; view prefix sums recover positions without
rewriting an unchanged suffix. There are no flags, pointers, per-token allocations, decoded copies
or numeric values; the C layout is target-native, not a disk format.

The stream keeps only metadata, including the exact source revision and length, never source
ownership or a borrowed buffer pointer. Destroying the source leaves token metadata valid, but
token bytes are read only from the matching revision. A byte-changing edit leaves the stream
stale at its old revision until it is updated or relexed; a no-op edit keeps the revision and the
stream current. Revisions are source-local, so callers keep the stream/source association
themselves.

### Streaming and failure

Lexing calls `litryn_source_visit` once per revision; a private streaming state machine consumes
the spans directly, carrying only position, pending token start, mode, punctuation byte and small
state for a command opener and string escapes. It stores no span pointer, builds no span table
and needs no full-source copy or per-token seek. Ambiguous prefixes stay pending across a span
boundary: CR may acquire LF, a hyphen its comment partner, a string backslash the quote it
shields. Text, identifier and digit runs continue across callbacks. Each byte is consumed once,
with no retry loop or backtracking; EOF flushes the pending form, giving unterminated kinds where
they apply. Work is O(N + P + T) for N bytes, P spans and T tokens, with constant scanner state
and checked positions and growth.

The full path stages tokens, freezes them into immutable blocks and publishes revision and length
together only after success. Allocation failure (including during final emission), overflow,
invalid arguments and revision mismatch leave the previous stream unchanged; allocator side
effects such as consumed arena space are not rolled back. Empty input allocates nothing. The
source stays alive and unchanged throughout, allocator callbacks must not reenter the source or
stream, and the expected revision is a stale-request check, not synchronisation. Malformed source
is data, not a failure.

### Lexical forms

| Kind | Lexical boundary |
| --- | --- |
| TEXT | Runs of otherwise unclassified bytes; slashes are text. |
| HORIZONTAL_WHITESPACE | Maximal ASCII space/tab runs. |
| NEWLINE | One LF, CRLF or isolated CR outside a larger candidate. |
| IDENTIFIER | ASCII name (letter start; letters, digits, hyphens) after a command opener; case-sensitive. |
| NUMERIC_CANDIDATE | Maximal ASCII digit run, not a complete numeric grammar. |
| PUNCTUATION | One byte of `()[]{},:.*-%`, or the backslash opening a command. Equals, backticks, dollars and greater-than signs are text. |
| STRING_CANDIDATE | Opening double quote through an unescaped closing quote. |
| UNTERMINATED_STRING | Opening double quote through EOF when no unescaped closer exists. |
| ESCAPE_CANDIDATE | Backslash plus the next byte, or a backslash at EOF. |
| LINE_COMMENT_CANDIDATE | `--` at a line prefix (only spaces/tabs, or the complete BOM, since the source start or the last line ending) through the bytes before the next CR/LF or EOF, whatever follows it. A mid-line hyphen is PUNCTUATION. |

A backslash followed by an ASCII letter emits a one-byte PUNCTUATION opener and primes an
IDENTIFIER; other backslash pairs are ESCAPE_CANDIDATE, even where the pair splits CRLF or a UTF-8
sequence. `@` and `#` are text; in a value `#` begins a [colour](#values). Numeric candidates stop at non-digits: decimals, signs and units
are [values](#values), and several tokens may form one value without losing their spelling.
Strings consume newlines and comment-looking text; a backslash shields exactly one byte from
termination, and escape names are neither validated nor decoded. The ledger is context-free: the
parser decides code and text, splits candidates (a quoted candidate in prose is not a string) and
owns braced Content, quantity arithmetic and Lua boundaries, with no lexer Lua mode.

### Tests and tools

`test_lexer` checks every stream for positive contiguous ranges, exact end coverage and
reconstruction through `litryn_source_copy`, over ASCII, UTF-8, malformed and every possible
byte, BOM, NUL, every newline form, identifiers, punctuation, strings, escapes, comments, URLs,
numeric spellings, incomplete input and unchanged publication on failure. Fragmentation tests
compare every split of a mixed corpus, byte-at-a-time pieces, 24 chunk-size policies and every
truncated prefix, and confirm that the pieces really are separate spans; fixed-seed properties
apply 32 edits to each of 128 arbitrary-byte inputs, comparing fragmented with flat lexing and
exact reconstruction after each edit. Allocator-failure sweeps cover creation, every growth
allocation and EOF-only emission, checking leaks and retention of the previous stream.

| Build option (default OFF) | Builds |
| --- | --- |
| `LITRYN_BUILD_LEX_DUMP` | `litryn_lex_dump FILE`: reads binary input with host stdio and prints each range, kind and escaped bytes; smoke test `litryn.lex_dump`. |
| `LITRYN_BUILD_PARSE_DUMP` | `litryn_parse_dump`: prints the syntax tree through the public queries; smoke test `litryn.parse_dump`. |
| `LITRYN_BUILD_BENCHMARKS` | Among the benchmarks, `litryn_lexer_bench` (five full lexes of 1 MiB and 4 MiB prose, 1 MiB syntax-heavy text, and the 4 MiB prose in 32,768 spans), `litryn_parser_bench`, `litryn_inline_incremental_bench`, `litryn_lowering_bench`, `litryn_authored_reuse_bench` and `litryn_authored_update_bench`. Each reports the counts that interpret its timings, which are observations, not guarantees. |

## Grammar

The grammar is normative. Its productions and token rules are complete here; [LANGUAGE](LANGUAGE.md)
gives each construct's meaning, and is linked rather than restated.

### The root

The file root holds declarations, definitions, imports, one `\lua` setup, whitespace, comments
and the preamble ([PUBLISHING](PUBLISHING.md#the-root)). The grammar parses any bytes losslessly
into one internal root Content node, with the prose rules below applying there too, so nothing is
lost and an unsupported document stays editable. A declaration is a statement of its own wherever
it stands on its line: it ends where its call does, and a line of text ends before one. Admission
decides afterwards: root text, a bare Content group or a call with no receiver is refused at its own
bytes, from the node alone, without running anything.

### Prose and Content

Braces delimit a command's body (Content, or the brace-literal body of `\verb` and `\verbatim`)
and a prose script's text; inside maths they are TeX groups. In text a `{` that none of these
takes opens no group (LANGUAGE §2): `a {b} c` is the located syntax problem `BARE_GROUP` at the
whole group, which stays parsed for recovery with its bytes kept; `\{` and `\}` write braces.
Code (the root and the bodies of parts) admits no text, and its readers locate a group there
([the root](#the-root)). Blank physical lines separate paragraphs; soft line endings and
horizontal whitespace normalise for presentation without changing source. LF, CRLF and CR are
preserved. An initial UTF-8 BOM is preamble, not content; an interior U+FEFF is data.

A backslash followed by an ASCII letter starts a command; `\(` opens inline maths. A backslash
followed by other ASCII punctuation is a literal punctuation escape, including `\\`, `\{`, `\}`,
`\_` and `\$`, except `\-`, a discretionary hyphen (U+00AD: a break the line breaker offers
whether or not the paragraph hyphenates, shown as a hyphen only where a line ends there; a word
holding one breaks only there). `\--` writes two hyphens: the escape `\-` and a hyphen, which
never open a comment, so a line of text may begin `\-- `. Other pairs and a trailing backslash
are diagnosed.

**Inline maths.** `\(` … `\)` holds TeX maths notation as exact bytes: `\(a^2 + b^2 = c^2\)`. The
payload is read in backslash pairs, so `\\` never closes it, and braces nest; it ends at the first
unpaired `\)` and may span soft line endings. Unterminated maths stops before a blank line, end of
input or an unmatched `}`, so it never swallows its enclosing body, and receives
`UNTERMINATED_MATH`. Comments and commands are data inside it. Lowering makes it one MATH leaf
read as notation where it is set ([LANGUAGE](LANGUAGE.md#maths)).

**Unclosed inline bodies.** The body of `\strong`, `\emph`, `\strike`, `\underline`, `\color`,
`\format`, `\nobreak`, `\link`, `\heading`, `\caption` and a prose script is inline text, one
paragraph, decided from the built-in name only. Left unclosed, it ends before the blank line that
ends its paragraph: its closer is MISSING there and the following paragraphs keep their own
structure, so a half-written `\strong{` never takes the rest of the document. A blank line inside
such a body that is closed later is the same recovery: the later `}` closes the enclosing body.

**Missing bodies.** A command of text that takes one body ([LANGUAGE](LANGUAGE.md) "Bodies") and is
written without it has a MISSING opening brace where its name or its options end, decided from the
built-in name only; written as an option's value, as in `for: \heading`, it only names the command.

**Table cells.** Directly in a `\row`'s one braced body (decided from the built-in name and
position only, never from declarations), `|` is a `CELL_SEPARATOR` node that ends the cell's
paragraph: `\row{a | b | c}` holds three cells. The rest of a row's line after its opening brace
or a `|` is trivia, not a blank line, so a row may spread over lines; a real blank line in a row's
body is a lowering error (a cell of paragraphs is written `\cell{…}`). Inside `\cell{…}`, nested
braces, formatting bodies, option lists and every other body, `|` is text; `\|` writes a `|`
anywhere. Parser checkpoints hold this state, as they hold whether text is code.

**Scripts.** `^{…}` and `_{…}` make a superscript or subscript of their braced text (`1^{st}`,
`H_{2}O`). Each is a fixed wrapper like `\strong{…}`: one header token `^{` or `_{`, inline
children and `}`. A `^` or `_` not directly followed by `{` is text, so `field_notes.txt` and
`H_2O` stay as written; `\^` and `\_` escape the marker. A `{` after a script's `}` is a bare
group (`BARE_GROUP`). Setting is in [LANGUAGE](LANGUAGE.md#scripts-in-prose).

Equals, list-like prefixes, greater-than signs, stars, tildes, backticks and dollars have no
structural, formatting, code or maths meaning. Besides inline maths, the only opaque literal form
is a [literal group](#literal-groups) at a command input or value; around it, commands, braces,
escapes and comments obey this grammar, and quotes in prose protect nothing. `\space` is an
explicit space, `\newline` a forced line break and `\blankline` a persistent empty paragraph
([EDITING](EDITING.md#whitespace-and-line-breaks) owns their display and editing). Parentheses hold options and braces
hold content: empty options `()` end a name before text, and `{}` is always a body.

### Commands and attachment

Names are case-sensitive ASCII letters, digits and hyphens beginning with a letter; a hyphen
continues a name only when a letter or digit follows it (LANGUAGE §12, "Tokens"). Qualified names
join segments with adjacent dots. So `\a--b` is `\a` followed by prose `--b`, `\a-` is `\a`
followed by a hyphen, and `\my_note` is `\my` followed by the text `_note`; an underscore is never
part of a name. `\house.note` is one qualified generic call; [a `\use`
declaration](LANGUAGE.md#project-local-libraries) gives two segments their meaning.

```ebnf
command = "\\", qualified-name, arguments?, input? ;
input = body-gap, content | literal ;
body-gap = horizontal*, (newline, horizontal*)? ;
horizontal = " " | "\t" ;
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

`T` is spaces, tabs, physical newlines and comments; opened arguments may hold blank lines, so
long declarations wrap inside `(...)`. Arguments touch the name. A braced body can follow the name or
arguments across spaces, tabs and at most one physical newline (LF, CRLF or CR). Only a successful
brace match takes this gap as command trivia. Thus `\strong {x}` prints just the bold x, and
`\format(font-size: 14pt)` may put its opening brace on the next line. A blank line or comment
prevents attachment. Otherwise the surrounding flow keeps the whitespace, so `A\newline (Aside)`
and `A\newline()(Aside)` keep their parenthesised text. Literal openers still touch the name or
arguments, and scripts require `^{` or `_{`.

One options list precedes at most one body, braced or a literal group (LANGUAGE §12); anything
after the body is text, so in `\pair{A}{B}` the `{B}` is a bare group. An option value is never
text in braces: `\pair(label: {Caption}){A}` is diagnosed (`CONTENT_VALUE`), and `[[…]]` writes
literal text. No unbraced word attaches, parentheses after Content are prose, and no declaration
changes parsing or attachment. Fixed presentation commands require exactly one Content
input; Lua's first body is opaque and extra groups use ordinary Content recovery.

A command written without options or a body ends at a space, punctuation or a line end; before a
letter, a digit, `(`, a hyphen that a letter or digit follows, or a dot that a letter follows,
empty options `()` end it
(`\newline()word`, `\page-number()(draft)`; LANGUAGE §12). Empty options are accepted after any
command and mean nothing, so `\strong(){word}` is `\strong{word}`; a command whose options are
required reports them missing. `{}` is always a body, read as any other: after a command that
takes none (the spacing atoms, `\document`, `\page-number`, `\page-count`, `\ref`, `\contents`,
`\endnotes`) it stays in the invalid owner, diagnosed `CONTENT_COUNT`, and a declaration, page-tree
call or `\command` that takes none refuses it where it is read. A call written as an option value
takes its body as written: `fill: \tint(rust, amount: 40%)` and `decorations: [\folio]` have none,
and `\tint(rust){}` is refused where the value is read. The value calls whose body is what they
describe, `\group`, `\path`, `\union`, `\intersect` and `\subtract`, judge an empty body
themselves (`mask: \group{}` is an empty mask), and `\lua`'s body is Lua. A declared string or
number written as a command (`\edition`, `\edition()`) is not built; `\edition{}` is not either.

The context-independent native catalog (`src/command_names.c`) is `document`, `strong`, `emph`,
`strike`, `underline`, `color`, `nobreak`, `format`, `block`, `align`, `quote`, `heading`, `verb`,
`verbatim`, `equation`, `link`, `ref`, `page-number`, `page-count`, `list`, `item`, `figure`,
`table`, `row`, `cell`, `caption`, `contents`, `footnote`, `endnote`, `endnotes`, `newline`,
`space`, `tab`, `blankline`, `command`, `use`, `include` and `lua`. `document` and `blankline` have
block placement; presentation wrappers preserve paragraph flow through their braces. `footnote` and
`endnote` stand inside their paragraph like a presentation wrapper, but their body is parsed as an
item's, with paragraphs of its own: a blank line inside separates the note's paragraphs, never the
paragraph around its mark. `heading` parses like `format` (one options list, one Content body);
lowering requires it to stand alone on its physical lines in story Content
([LANGUAGE](LANGUAGE.md#heading)). `verb` and `verbatim` take one literal body, braced or
a literal group. `verbatim`, `list`, `figure` and `table` may stand anywhere in a paragraph's
text: on lines of their own the parser reads a standalone construct between paragraphs, within a
line a construct of its paragraph, and lowering admits both, so a line break never decides what a
block means (LANGUAGE §1 P9; [LANGUAGE](LANGUAGE.md#blocks-inside-a-paragraph)). Inside a
formatting command none of them is admitted. Generic calls, `command` and Lua have contextual
placement; the body of `command`, like that of `lua`, is Lua read with Lua's rules. An
undeclared name has no native meaning and reaches the ordinary unresolved-command outcome;
reserved names cannot be declared or implemented.

Where a built-in command may stand is said once, by the table in `src/command_names.c`: what each
is and what its body holds. Lowering reads it for every body (`litryn_command_within`): a call in a
body with no place for it is lowered as invalid content with `LITRYN_AUTHORED_LOWERING_PLACE`, and
stands as its bytes. What stands at the root is judged from the same table where the root is read
(`litryn_publish_root_content`), as a lowered text need be no file; the language server offers a
command, and words the problem (3321), by it too.

At the root the native collector admits only the declarations in
[PUBLISHING](PUBLISHING.md#the-root), written with the same syntax; no token or attachment rule
depends on them. The [page tree](PUBLISHING.md#the-page-tree) bodies of `page`, `spread`, `group`
and `artwork` admit only `frame`, `image`, the drawn shapes, `group` and artwork uses, per the
owner's rules; a `paginate` body is its text, ordinary Content; in an `artwork` body a `frame`
holds its own text; sibling order is paint order. These are collector rules, not syntax: the
bodies parse as ordinary Content, including the inline paragraph envelope and whitespace between
siblings, and prose inside a visual body refuses at its own bytes. Paginate and story Content
keeps normal formatting and calls of declared commands.

### Literal groups

A literal group is `[` + N `=` + `[` … `]` + N `=` + `]` with N ≥ 0. It is recognised only where
a Content input may attach (directly adjacent, including the compact formatting commands:
`\strong[[x]]`) and where a value may start; bare `[[` in prose and a lone `[` anywhere are text,
and recognition never depends on what is declared. The payload is the exact bytes before the first
closer of the same level; commands, comments (including line-start `--`), braces, backslashes,
quotes and other-level brackets are data: `\x[=[a ]] b]=]` has payload `a ]] b`. When a line ending
immediately follows the opener, that line ending and one immediately before the closer belong to
the delimiters, so

```text
\x[[
line one

line two
]]
```

has the payload `line one`, LF, LF, `line two`. The closer of a `\verbatim` takes the line it stands
on, whatever follows the opener: where only spaces and tabs come before it on that line, they and the
line ending before them belong to the delimiters, so a listing and its closer may be indented as the
text around them is. An unterminated group owns through EOF and receives `UNTERMINATED_LITERAL` at
its opener.

**Literal braced bodies.** After `\verb`, `\verbatim` and `\equation` (and their options), `{`
opens a literal body instead of Content: braces only nest, and commands, comments, backslashes
and quotes inside are data. It closes at the matching `}`, with the same line-ending rules; an
unterminated body owns through EOF with `UNTERMINATED_LITERAL`. Recognition depends only on these
built-in names; text whose braces do not balance uses a literal group: `\verb[[a } b]]`.

As a command input a group is Content holding one Text with one verbatim fragment, or in a
`\verbatim`, whose lines show as lines, one for each with its line ending; as a value it is a String
over all its lines, with no escape processing. An `\equation` is one formula over all of its lines.
`\lua` takes only a braced chunk. The receiving command decides how the payload's whitespace
displays ([LANGUAGE](LANGUAGE.md#literal-text)); the bytes never change.

### Values

```ebnf
value = string | boolean | sentinel | color | symbol | content | literal | record | list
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

Numbers are plain decimals: leading digits, an optional fraction with digits and an optional
contiguous unit or `%` suffix. There are no exponents: `1e3` is the number 1 in the unknown unit
`e3`. `.5` and `1.` are invalid; write `0.5` and `1.0`. Adjacent signs are literal spelling and
separated signs unary operations; arithmetic has conventional precedence. A name in arithmetic is
an operand a [shared value](PUBLISHING.md#shared-values) must supply; a lone name stays a Symbol,
read as its receiving field's schema says. A call is an operand too: in `\gutter(2) + 1mm` a
[value function](SCRIPTING.md#declarations) supplies it, and a lone call stays a call value. A
binary `+` or `-` needs a space or line break on each side (LANGUAGE §2 and §12, "Values"): `1+2`,
`a -b`, `5mm-2mm` and `a- 2` are each the located syntax problem `OPERATOR_SPACING` at the
operator, bytes kept; a leading sign is written against its number (`-5mm`, `3 - -2`). Names hold
`-`, so `width-margin` is one name. Option lists are code, so `3 -- note` is 3 followed by a
comment. The exact runtime and units are in [PUBLISHING](PUBLISHING.md#exact-values).

`#` and the letters and digits after it are one value: a colour when they are six hexadecimal digits
(`#0a0ac8`, `LITRYN_SYNTAX_COLOR`, lowered to the scalar 0xRRGGBB), else the located syntax problem
`COLOR_DIGITS` over them all, bytes kept.

`[a, b]` is a list (a Sequence value), `[one]` a one-element list and `[]` the empty list. `()`
is the empty Record and `(1 + 2)` grouping; a parenthesised value list such as `(a, b)` or `(one)`
is invalid. `[[` and `[=` at a value start always open a literal group, so a list whose first
element is a list is written with a space: `[ [1, 2], [3] ]`. Complete qualified names are
recognised before keywords: `true.value` is a Symbol. Bindings use one colon; `:=` has an invalid
value start. Duplicate names and ordering mistakes are kept for consumer diagnostics. A command
call may stand where a value goes (`fill: \linear-gradient([a, b], angle: 90deg)`,
`for: \heading(level: 2)`); each receiving option decides which calls it admits. A bare name
followed by arguments, such as `asset("x")`, is invalid value syntax.

Quoted values use double quotes and cannot hold unescaped physical newlines, ASCII controls or
invalid UTF-8. Escapes are `\"`, `\\`, `\n`, `\t` and `\u{HEX}` with one to six digits naming a
Unicode scalar; any other character is written with `\u{…}`. Invalid spelling is kept with
diagnostics; there is no interpolation. Syntax does not certify admission: each native schema
validates type, range and context ([VALUE_MATRIX](VALUE_MATRIX.md)).

### Comments and Lua

Where a comment may open depends on whether the bytes are code or text. **Code** is the file
root, every option list `(…)`, and the bodies that hold parts and never text: those of `\page`,
`\spread`, `\group`, `\artwork`, `\list` (between its items), `\table`, `\figure`, `\path`,
`\union`, `\intersect` and `\subtract` (`litryn_command_holds_parts`, the one list of them). Every
other body, including a `\paginate`'s text, a `\row`'s cells and formatting bodies such as
`\strong{…}`, is **text**. The choice depends
only on these built-in names and position, never on declarations. In code `--` opens a comment
anywhere on a line, so a declaration can carry a note: `\let(ink: …)   -- CMYK black`; between the
parts of a body white space is trivia as a comment is, never a Text. In text `--` opens a comment only
as the first text of a physical line after optional spaces/tabs (at the source start, after the
BOM preamble, or after LF, CR or CRLF) and only when a space, tab, line ending or end of input
follows; `--note` at the start of a text line, `Run tool --help` and `A -- B` are prose. Every
comment ends with its line, excluding the line ending; there are no long comments (LANGUAGE §2).
So in code `--[[` opens a line comment like any other `--`, and in text a line beginning `--[[`
is prose. Comments contribute no guessed space. Quoted values and Lua islands own their bytes
(Lua `--` comments are Lua's); slash spellings are prose. No edit makes a comment of text or text of
a comment: a `--` of the text that comes first on its line is written `\--`
([EDITING](EDITING.md#the-general-edit)). One reader (`litryn_parser_comment_opens`) decides where a
comment opens for parsing, the command-gap checks and the planners; the lexer's
LINE_COMMENT_CANDIDATE is only its context-free candidate.

Exact `\lua{...}` owns an opaque Lua chunk; other argument shapes are diagnosed, and qualified
`\package.lua` is generic. A separate non-executing boundary scanner, matched to the pinned LuaJIT
lexer, keeps Lua-owned bytes conservatively: normal-state table braces nest; single and double
strings, escaped physical newlines, `\z`, short comments and exact-level long strings and comments
protect their contents. Only a normal-state zero-depth `}` closes the island. A BOM and an initial
`#` line are recognised only at payload start. Function/end keywords do not balance braces; `//`
is not a Lua comment. Unclosed long regions and tables own through EOF; an unescaped newline in a
short string diagnoses the string and resumes scanning. Balanced boundaries are not evaluation
admission: the [Lua 5.1 contract](SCRIPTING.md#admitted-subset) refuses extensions and script preambles without
rewriting their source.

### Recovery

Malformed input returns an error-bearing tree, lowered and published like any other: each problem
composes as its stand-in ([LANGUAGE](LANGUAGE.md) "Problems and their stand-ins"). Frames keep
their actual delimiters and context. A missing value, comma or closer becomes zero-width metadata
with owner, context and insertion location, without consuming the synchroniser; invalid regions
keep their original bytes. Ancestor closers unwind incomplete frames; unrelated closers become
error leaves. Safe line-start commands and sibling bindings recover unfinished structural values,
and valid values may span blank lines. A Lua value takes precedence over line-start recovery only
where a new value is permitted; existing arguments and sequence items still need commas, numeric
operands stay numeric-only, and an incomplete child never consumes an enclosing closer. Unknown
commands are safe restart points outside comments and Lua islands. Recovery stays local (an
unclosed inline body ends before its paragraph's blank line), never escapes a comment, literal or
Lua payload, and at EOF creates missing metadata, never bytes. An authored node lacks a part where
it or one of its entries does; a child that does is a problem of its own, so the nodes round it are
whole (`litryn_authored_construct_info.complete`). One that lacks no more than the closer of a body
of blocks is set as if it were there (`closes`). Each step consumes input, ends a
frame or changes recovery state.

## Concrete syntax tree

### Records and queries

`include/litryn/syntax.h` declares the tree: `litryn_syntax_tree_parse` builds it in full and
`litryn_syntax_tree_update` incrementally; node, child, sibling, slice, ledger-token and
diagnostic queries read it. Syntax uses indexed records, ordered children, source ranges, token
slices and zero-width missing nodes. The parser cursor borrows its current span from the
unchanged source. A lookahead copy can cross into later pieces independently. No borrowed
pointer survives a parse. The parser may split ledger candidates without flattening or
preprocessing the source. Source revision and length must match every
input association. Node indexes are revision-local: never persistent identities or edit
permission, and invalidated by every successful replacement, even where records were reused. The
public queries, the source accessor and the dump tools inspect this one tree; canonical leaves
cover every source byte once, and the tree's own ledger keeps independent byte coverage.

Tokens and syntax live in private immutable payload blocks of at most 128 records. A published
snapshot indexes views of those blocks with an immutable AVL sequence: dense leaves hold up to 16
view descriptors and internal nodes keep checked record-count, metric-sum, minimum-depth, view,
leaf, node and height summaries. Descriptors hold only block-local ranges and metrics; absolute
ordinals and byte prefixes accumulate from the root. Full construction builds the balanced index
once from a temporary descriptor vector, which is released, not kept as a flat directory. Token
records store widths; syntax is frozen into preorder records with relative subtree counts, leaf
widths, local diagnostic offsets and restart checkpoints. An absolute query descends the index and
scans at most one descriptor leaf and one 128-record block; sequential copy and export use an
ordered cursor, and parent lookup searches backward by minimum-depth summaries. Block addresses,
view indexes and reuse are private cache details, not identities. A payload block is never treated
as mutable because its reference count is one; an append tail is always separate staging. An update
retains complete index subtrees, which keeps their payloads alive without walking descendants, and
copies only boundary leaves and join paths; the checked, non-atomic reference counts rely on the
host's serialised calls. Where two parts of a sequence meet, neighbouring views of 64 records
together or fewer are copied into one block of their size, and so is a view of less than half of its
block (`LITRYN_BLOCK_JOINED`): in however many places a text was edited before, n records lie in at
most 2n/65 + 2 views, whose blocks have room for at most 2n + 128. A record is copied as it is, so
none says where in its sequence it stands. Every sequence of `src/blocks.h` keeps this bound, the
stages' too.

### Standalone constructs

Content frames own braces, and Content children are collected iteratively, so sibling count does
not consume recursion. A line that may hold a standalone construct is parsed once: the construct
is kept when nothing but trivia follows it on its line; otherwise its nodes, diagnostics and
checkpoints are rolled back and the line is a paragraph. A paragraph decides whether its next
line starts a standalone construct by parsing that construct on a copy. Both verdicts are
remembered for their position and parser state for the rest of the parse, across roll backs, so
constructs nested `d` deep, under prose or with text after them, take about `d^2/2` construct
parses, never `2^d`. A private control that parses every line and look ahead afresh is the memo's
oracle. Presentation wrappers preserve
paragraph flow; blank lines can split flow inside a wrapper.

The command-gap scanner commits only a found suffix. Checkpoints keep positive and negative
lookahead dependencies through the first non-gap byte, so editing a later opener or barrier
restarts the earlier owner whose decision depended on it.

### Publication and limits

The parser builds nodes, diagnostics and checkpoints in blocks of 128 at stable addresses (no
doubling or copy; a roll back cuts the length and keeps its blocks), then freezes a region in two
preorder walks: the first counts each subtree's records and nodes, the second appends every record
complete, in order, into the tree's block sequence. The tree keeps its own token ledger, which
outlives the stream's replacement; where stream and tree share one allocator it shares the
stream's token blocks instead of copying them. A complete tree is swapped in only after staging
succeeds: allocation or overflow failure preserves the published syntax, and syntax diagnostics
are separate from operational failure.

The parser has a checked recursion bound of 64 (`PARSER_DEPTH_LIMIT`). At exhaustion a diagnosed
region owns the remaining bytes through EOF and frames unwind. Binary chains are iterative and
consume no further depth. Consumers traverse large trees iteratively; lowering reads the frozen
tree in one walk over its records in id order (`litryn_syntax_walk`).

`test_parser` and `test_syntax_revision` cover byte coverage, recovery, contextual slices,
standalone constructs nested 28 deep, and allocation failure with the previous tree kept.

## Authored model and storage

### Contract and meaning

The public inspection contract is **26** (`LITRYN_AUTHORED_CONTRACT_VERSION` in
[authored.h](../include/litryn/authored.h)). It describes the current model, not a serialised
compatibility format: clients rebuild against the current declarations, and result checks
(`litryn_authored_result_contract_version`) reject another contract. Source revision says nothing
about grammar or ABI compatibility.

`litryn_authored_lower_full` takes one matching Source/CST association and a caller SourceId. It
walks ownership in order, classifying each child as meaning, origin-only syntax, trivia or
diagnosed recovery. It never reparses, executes, resolves symbols or applies schema defaults; the
complete result is staged with caller-owned allocation and published only after validation.

A result has one Document with root Content, Paragraphs and paragraph separators, Text, the fixed
wrappers (Strong, Emphasis, Strike, Underline, Superscript, Subscript), MATH leaves, ordinary
invocations, values and diagnosed recovery. The native core forms, each an ordinary invocation
with a core tag, are root document configuration, Style, Block (`\block` and `\quote`), Heading,
Code, Listing, Equation, Link, Ref, Page-number, Page-count, Contents, List, Item, Figure, the
figure's picture, Caption, Table, Row, Cell, Blankline, Footnote, Endnote, Endnotes and
Anchored. Lowering distinguishes the two kinds of note once. Semantic indexing and assembly
read the same tag. Both kinds share body and nesting rules. An `\image`, `\group` or drawn shape (`\rectangle`,
`\ellipse`, `\line`, `\path`, `\union`, `\intersect`, `\subtract`) written directly in a figure's
body is that figure's picture: the figure reads it, and nothing calls it or places it in a page
tree. Anchored is one of those written in a story's text outside a figure, or in the body of an
artwork's use or decoration written in a page tree or a `decorations:` list; written
`anchor: above`, `top` or `bottom` it must stand alone on its lines, else it stands in its line.
Any other call written so in a story's text (an artwork's use, whose name lowering cannot resolve)
must stand alone on its lines too and stays an ordinary invocation. Unknown names remain ordinary
invocations. There are no source-constructor or module payload families.

Values are String, Number, Boolean, Sentinel, Symbol, Record, Sequence, Content, a command call,
Unary/Binary numeric expression and Lua. Value syntax is shared; consumers admit only their schema's
types, and a Symbol is not a context lookup. Lua inspection reports completeness and source origins.
A literal input is Content whose single Text has one `VERBATIM` fragment over the exact payload, or
a `\verbatim`'s with such a Text for each line; a literal value is a String with one literal-bytes
fragment. Runtime operations are in [SCRIPTING](SCRIPTING.md).

Entries keep ordered positional arguments, named bindings and Content inputs; one argument is
never substituted for another. The Document keeps every configuration declaration and conflict
diagnostic without replacing root Content. Strong, Emphasis and Style are transparent flow
owners: braces create no paragraph boundary. Blankline is one explicit empty paragraph position
in compact invocation storage, not fabricated Text. Text fragments keep literal bytes, escaped
punctuation, horizontal and soft whitespace, explicit space and forced line breaks, so source and
display lengths may differ ([EDITING](EDITING.md#selection-and-mapping)). Strings keep their spelling with
independently validated escape and scalar information; a consumer decodes them.

### Identity and origins

SourceId is a caller-assigned nonzero identity for one logical source, not an address or offset.
A source association records revision and length, not a content hash, so equal numbers alone
cannot prove the caller supplied the right Source. Compaction keeps the association; an edit makes
the result stale for source access and editing. Handles and interned-name indexes are local to a
result; reused records grant no persistent identity. Result metadata may outlive its CST and
Source, but reading source-backed values needs the matching live Source; no piece pointer or
source snapshot is kept.

Origins record source entry, byte range, role and optional occurrence. Whole envelopes may overlap
descendant origins; only lexical and CST leaves partition source. Noncontiguous text uses ordered
fragments, never invented ranges. Empty Content, empty payloads and missing syntax keep distinct
zero-width origins. Names, operators, values, arguments, bodies, payloads, delimiters, grouping
and insertion locations identify actual bytes. Generated content has runtime provenance, never
fake authored origins or inverse-edit permission.

### Errors and commitment

Malformed source lowers successfully into a diagnosed result. Missing nodes, invalid values and
issues keep ownership and source editability; missing syntax is distinct from an invalid but
closed descendant, so an invalid value inside closed Content does not mark its delimiters missing.
Lowering substitutes nothing for a problem; evaluation sets a diagnosed node in text (an invalid
region, a bare group, a construct carrying its own issue, an unknown command) as its stand-in, its
exact bytes in a generated, read-only problem mark ([LANGUAGE](LANGUAGE.md) "Problems and their
stand-ins"), while a node whose issues are only its descendants' is read as written. Operational
failure (allocation, overflow, stale association, internal bounds) publishes no partial result; the
caller allocator stays valid through destruction.

Inspection grants no permission to edit. Source planning validates exact current ownership,
schema and Unicode boundaries ([EDITING](EDITING.md#the-edit-contract)); the native session
reserves history and projection before an atomic source commit, and rendering may fail
independently.

### Storage

A result owns its SourceSet, contract version, Document root, records, relations, origins, issues,
names and fragments, and keeps no source-piece, token, CST, builder or caller-descriptor pointer.
Source-backed queries need matching SourceId, revision and length; same-revision compaction is
valid. Common node headers hold kind and flags, a payload-family index and ordered ranges for
children, entries, references, origins and issues. Dense tables store Document, Text, String, Lua,
invocation, binding, number, scalar, named-value, expression, Missing and Invalid payloads; plain
structural nodes need none. Text and String use fragment ranges, qualified names segment ranges;
there is no maximum-sized union or allocation per node.

Children and labelled entries are ownership edges; references, including the Document's body
projection, are not. Content values own one Content child, and root configuration never replaces
root Content. The invariant checker proves one-parent ownership, acyclicity, valid references,
payload consistency and complete bounds, in time linear in records and edges.

The private builder uses checked staging vectors and postorder targets; failure is sticky and
safely destructible. Finalisation validates the root and SourceSet, allocates 128-entry table
blocks, copies the staged records, checks the result and assigns the output only on success. This
flat backend is the full-lowering oracle: fixed-block directories answer handle and ordinal
queries, and byte copies use Source's range accessor. Logical comparison maps ownership
correspondences and compares payloads, references, expanded origins and issues, ignoring handle
numbering, table order, allocation history and block placement, so a reusable result never
validates itself by its own representation.

An origin group names a SourceSet entry, base offset and bounded extent; origin records store
relative offset, length, role and occurrence, and queries expand them to current ranges with
checked arithmetic. Missing nodes have explicit zero-width insertion origins. These locations are
not persistent anchors. Flat lowering uses one source-wide group; the reusable backend groups
origins by Content owner, keeps immutable pages and an ordered placement index, so unchanged
records survive source shifts without rewriting suffix origins.

Paragraphs own source flow. Transparent formatting bodies keep Text and actual paragraph
separators without duplicating wrapper ownership; several derived paragraphs may share one
authored owner, told apart by event and fragment ranges.

`test_authored` checks every kind and payload, invalid descriptors, source associations, contract
mismatch, ownership, detached lifetime and allocator failure; `test_lowering` checks the real CST
mapping and exact origins.

## Incremental parsing and lowering

Each phase updates from one exact committed transition ([EDITING](EDITING.md#transitions)).
Incremental lexing needs the stream at the old revision and the source at the new; parsing also
needs the updated stream at the new revision and the tree at the old; lengths must match the
transition. Invalid, stale, overflowing or allocation-failing calls publish nothing and leave the
old object intact and stale, and each phase may be retried or replaced by its full path. Reuse is
private: it changes no grammar, recovery, source authority or public identity, and never rests on
equal bytes alone. A suffix is reused only after old and new parsing reach corresponding
structural positions with equivalent state; no author-visible synchronisation construct exists.

### Incremental lexing

The lexer treats a batch as ordered lexical islands, validated and indexed once. For each it
restarts at the token before the affected maximal token, reconstructs the only state that crosses
a complete token (`\` before an identifier), and scans the final new source with the same state
machine. It converges only after a complete neutral token whose kind, width, punctuation, mapped
old range and old and new changed endpoints match; that token is newly emitted, the verified gap
is shared, and scanning resumes at the next mapped restart. Neutral boundaries are completed
newlines, strings, two-byte escapes and punctuation whose run cannot continue (a matching `\`
reproduces the command state on both sides); runs, identifiers, numbers, text, line comments,
unterminated candidates and ambiguous prefixes never converge, and the idle mode alone is no
proof. Overlapping restarts, a candidate crossing a later edit, or no convergence merge islands,
so a string, comment or run may scan through EOF; EOF finishing runs only at real EOF.
Monotonic old/new cursors map ranges, so work is O(changes + bytes and candidates scanned +
index paths), never scanned tokens times changes. The full lexer is never called.

Each successful incremental publication owns one private latest-update descriptor: the exact
transition, the ordered replaced old/new token intervals, byte envelopes, change coverage and
publication serials, with no token or source pointer and no history chain. A later update replaces
it; a full lex clears it, even at the same revision; failure preserves stream and descriptor, so
the parser may retry against the same publication. The private `LITRYN_ERROR_LIMIT` visitor stop
counts as convergence only when the scanner set its scoped convergence flag; parser capability
fallback uses a separate unsupported flag, and allocation, overflow and reference limits
propagate as errors with the old phase kept.

The tree records which token publication produced its ledger. When the current descriptor matches
it, ledger construction shares every certified unchanged prefix, gap and suffix of the old ledger
and copies only the replaced intervals; parser and lexer allocators stay independent. Missing
correspondence uses the conservative single-envelope copy; present but inconsistent
correspondence is an error and never authorises reuse.

### Incremental parsing

Every child of the source, and of a Content body, begins with a restart point: the physical line's
state, the Content flow, the delimiter frames, whether the body is inline text, and the lookahead
dependency there. A body has them whatever command takes it: the text of a `\story`, `\paginate`,
`\page` or `\frame`, a `\block`, `\quote`, item, row, cell or note, an unknown command's body, and
those of one paragraph: a heading's, a caption's, a link's, `\nobreak`'s, `\format`'s and `\color`'s.
Left unclosed, one of these ends where the paragraph it stands in does, and an island in it ends
there too. A mark (`\strong`, `^{…}`) holds its words with no body round them: an edit in it is read
in the body round it, from the start of the mark.

In a paragraph each command, formula and script is a restart point too, so that a letter in it reads
the words and the command beside it, however long the paragraph is. A paragraph with a node of its
own holds them as its children. In `\block`, `\quote`, the bodies of one paragraph and a mark it has
no node: its records are the children of that, one of which ends before each command, and the
restart point there says that the paragraph goes on. A mark's first child has none, as most marks
hold a word or two, nor has what stands on lines of its own there: what the parser looks ahead at in
one counts from the last restart point before it. A restart point holds its line's indentation:
where an edit gives a line another, as a break put before a space does, the rest of that line is
read again. A command after a wrong one is read as if that were right, as the paragraph after it is:
each says what is wrong with itself.

Each line of a literal body, with its line ending, is a child with a restart point as well, so that
a letter in it reads that line, however many there are. The point says how many braces are open
there, or the level of the group's brackets, and whether the closer may have a line of its own; a
line reads on past the next one's spaces and tabs, as those and the line ending before them may be
the closer's. A change before the first line is read in the body round the literal, as the opener
may take a line ending, and so is one that moves its closer: what follows is read as what it is now.

To find a restart point among many inline siblings, the parser and the editor search the
syntax blocks for nodes with metadata at the child's depth. A flag can cover several depths
or a diagnostic alone. The node must be in the same body at the exact depth and carry a
checkpoint.

An edit is read again among the children of one body: the innermost that holds all its changes
between its delimiters. Each run of children the changes may alter is an island. It begins one
child before the first of them, since blank lines, markers, indentation and standalone status
depend on neighbouring lines; it restores that restart point, reads complete owners with the full
grammar, and ends where all that follows reads as it did: at a mapped, structurally corresponding
restart point of equal state, at the body's own closing delimiter where the rest of its line is
read by the same indentation as before, or at the source's end. The child before an insertion
directly after a construct's closing brace is that construct, so all of it is read again. An
island that does not end inside its body, because the edit closes the body early or opens one that runs past it, is
given up, and the edit is read in the body round it, and so on out to the source. The whole source
is parsed only when no body does: when an island in a body meets the source's end, as one in every
body round it would, when the islands given up have read more than the source holds, or when a
diagnostic of a node round the islands ends inside one.

A body inside an island, as one the edit parts in two or joins to another, and a paragraph or a mark
there take the children that stand as they stood from the last tree (`keep_children`) and do not
read them: the edit left their bytes, the parser meets the first of them in the state it was read
in, and they end before the first that the next change may alter and before the last of the body or
paragraph they were in, by which what follows it is read. In a paragraph the first of them is at a
restart point, and they end one command earlier where the next one begins a line, as whether the
paragraph goes on past that line's start is read from all of the line. Their records are shared, or
copied where the body now lies at another depth. The certificate states each such run
(`litryn_syntax_run`) round whose two bodies a decision reads the same
(`litryn_syntax_surroundings`): the nodes that hold them and the names that say what those are.
Where the name of a call went with the edit, as that of a second list joined to the first, the
authored update compares the two calls by their forms.

An island begins behind all that the changes before it wrote, and restores its restart point as it
is: the island before it ended where the whole state was equal, the relative distance of its
lookahead included. When an edit moves a root command at the start of a line, the update can retain
that command if the old and new incoming probes both end at its initial backslash and the remaining
restart state matches. Only that restart point's relative distance is rebound. Probes that reach
into indentation do not qualify. A lookahead dependency is a relative distance, so when what
follows a body, or one round it, depends on lookahead reaching back over the edit, the edit is read
in the body that holds that sibling and those restart points are recomputed; a dependency owner
without its own dependency also includes its preceding child, whose continuation decision read the
owner's first line. Unrelated chains of commands are not invalidated. The root BOM preamble is kept
when a reparse starts at byte zero. In a batch, an island that would converge where the next
change's island has already begun (adjacent edited paragraphs share that preceding sibling) parses
on through it instead of starting again, so a format over many adjacent paragraphs is one island
parsed once; it starts again only when holding the later change moves its start.

An edit to a formatting command's name or braces reparses the whole affected inline owner, and
later children are reused only after the next corresponding restart point. Formatting and malformed
syntax may extend the region until a later boundary. Deleting an opaque closer (Lua, literal group)
or creating an opener may reparse through EOF; recovery never escapes opaque ownership, and
candidate bytes inside Lua or comment payloads are never restart points.

An insertion exactly at a Content closer restarts within that body, including its
preceding restart point and any lookahead dependencies; a body with no child has no restart point
and is read from the body round it. The authored update moves the body's end and closing delimiter
past an insertion there. The opening delimiter and the body's start stay on the near side of a
leading insertion.

On convergence the replacement forest is frozen and spliced into the old preorder records: only
ancestor summaries and ancestor-local diagnostic offsets are rewritten, and unaffected payload and
index subtrees are shared. A multi-island batch composes prefix, verified gaps, forests and suffix
into one index with no flat view directory. The public update publishes only the replacement tree;
an optional private transition certificate (`litryn_syntax_tree_update_evidenced`) gives authored
lowering its evidence, which callers never construct.

### Incremental lowering

An authored update is tied to the source at the exact new revision and length, the current tree and
its transition evidence, the previous result and its private sidecar, and one SourceId; any wrong or
stale association rejects or falls back. The updater validates the parser's certified regions
against the old and new trees and the selected Content ownership before reusing records. It replaces
children of the one Content the parser's islands lie in, at any depth: the document's own, a story's
or paginate's text, or a body inside one (an item, a `\block`, a note, a literal), or of the one
paragraph there that holds them, one splice for each run of children holding changes. A
`\verbatim`'s literal is that one where its lines end as far before its closer as before; any other
is lowered whole. Each node round what is spliced is made again once, with its handle, whatever else
its body holds, a problem among it: what a node says of what it holds follows from its children and
entries alone, and is worked out again as they change. A splice covers whole children, and takes one
beside it where the region cannot be cut there (a comment that joins what it stands between, a child
with an issue that the edit may have made whole). Inside a declaration other than a text, a change
that touches the declaration's own name, arguments or delimiters replaces the declaration. A batch
may hold several certified islands. A `\document` is an item of the root like any other, however
many a file has and whatever is wrong in them: the Document names them in order, takes its settings
from the first, and holds a conflict at each later one. Evidence that cannot be widened uses full
lowering, which is correct behaviour, not an edit failure.

A run of children the parser kept is not lowered either, where the last result holds the Content
node, the paragraph or the mark they were in as a sequence: the region leaves it out, in a Content
from its first child on lines of its own to its last, in the others from the first to the last of
their marks, formulas and calls that no option places elsewhere (`litryn_authored_left_out`), and
says where it stands, and the splice hands that part of the old sequence to the new node with all it
holds, handles too (`litryn_authored_taken`). Only where the calls round the run are the commands
they were: they say which commands belong in it. Each is held so when it has more than
`LITRYN_REUSE_ITEM_NODES` nodes, a mark where no arguments, which are wrong there, follow it. Where
it is too small, the bodies in the run are looked at the same way: a long list in a short block goes
on as it is when the block is read again. The body goes on from the largest part it takes over, and
of a list parted in two only the smaller part's items are told that they now stand in another.

The changed interval is lowered by the same classification and building rules as full lowering,
never by parsing a slice; temporary staging wrappers establish Source, Document and Content
context and are not imported. Reusable results keep nodes, fragments, origins, issues,
definitions and indexes in persistent page sequences: untouched pages and subtrees are shared,
and boundary pages and directory paths copied. In a single read of an immutable result,
a child query may borrow the last leaf for that result and parent. Each reference still
resolves to a handle in the current result. The cursor cannot cross an update.
Every published origin is an exact current
coordinate; reused meaning never authorises a stale origin, and retired locators never become new
authority. Definitions and issues affected by the region are rebuilt and reindexed. The private
sidecar belongs to one result and revision; a full rebuild creates a fresh one. Known text,
paragraph and formatting transactions carry bounded certificates (source association, exact
changes, ownership facts) that justify only derived replacement; mappings and publication
permissions are rebuilt even where storage is shared, and source commitment stays with the
session coordinator. Publication is staged and failure-atomic. No resolver or evaluation result is
cached here.

A book (LANGUAGE §7) is lowered file by file. The result of the edited file keeps the nodes of each
other file as one more body, named by its source entry and taken in once from that file's own
lowering (`litryn_authored_reuse_book`), and every edit hands them on. The book is a view made at
each edit: the same storage with the root's children in reading order, as runs over those bodies,
and a Document and a root Content of its own. It costs what the edit does and one step for each
file, whatever the files hold; a file whose bytes changed is taken in again alone. The edited file's
own result does not tell of the others, so who reads one file meets that file's nodes; a session and
the language server both keep it as that file's (`litryn_library_book.own`).

### Complexity and limits

Lexical scanning is proportional to the restart-to-convergence range; grammar work to the
selected islands through convergence, each byte once; new records to replaced work plus the ancestor chain;
authored work to the changed records, owner subtree, boundary pages and local definition updates.
Unchanged suffix records are never rewritten because their positions moved, and work does not
scale with unrelated root children. A source seek descends the piece tree and scans one leaf, and
sequential reads visit only crossed pieces; index publication is proportional to changed
descriptors and records, boundary leaves and logarithmic join paths. Destruction and large
deletions reclaim storage whose last reference goes; full builds are proportional to all records.
Each index leaf allocates exactly the descriptors it holds. The authored update benchmark reports
the capacity of the payload blocks in records (`payload_room`). Each view counts its block’s
capacity, even when two views share a block. Edits do no whole-document compaction.
Measurements are in [EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md#source-storage).

There are no public persistent semantic identities, resolver caching or snapshot retention here.

### Oracles and tests

Full lexing, full parsing and full lowering are the oracles. `test_incremental` compares fresh and incremental lexing and
parsing, restart points included, and bounds what a letter, a break, and a body parted and joined
again read in a long body of each kind that holds paragraphs.
`test_authored_book` edits each file of a book at random and holds the view to every file's own full
lowering laid in reading order, what two views state as changed to what differs, and runs out of
memory at each allocation.
`test_authored_reuse` and `test_authored_update` compare every supported update with full lowering
of the same source, including malformed input, compaction, allocation failure and unchanged sibling
identity; equality covers kinds, roles, child order, fragments, origins, definitions, issues and
source association while allowing different physical sharing, and header-dependency tests check
bounded work. Failure-injection sweeps cover token and syntax staging, sharing, ledger replacement,
and retry and destruction after failure, checking allocation balance and byte-exact preservation of
the previous publication. What changed between two results (PUBLISHING "What changed between two
results") is read after every step of `test_authored_update`, in both directions and between results
many steps apart, and held against both trees node by node: every node outside what is stated is the
same in both, and no node is stated that the edit did not touch. A table writes out the exact bytes
stated for an edit of each kind.
