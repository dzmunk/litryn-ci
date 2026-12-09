# Language used by the native editor

Litryn stores source bytes exactly. Parsing is lossless and non-executing; explicit
native evaluation produces a derived document. There is no automatic source
migration or version sniffing. Invalid/unsupported input remains editable in source
and receives diagnostics rather than being rewritten.

## Prose and formatting

Blank physical lines separate paragraphs. Ordinary soft line breaks and whitespace
normalize for display while their original bytes remain stored. `\blankline`
represents a persistent empty paragraph. `\newline` forces a line break;
`\space` supplies an explicit space. [WHITESPACE](WHITESPACE.md) specifies exact
normalization, supported quantities and source-aware edit rules.

```litryn
\style(basic, font-family: "Tinos", font-size: 12pt)
\document(style: basic)

\paginate(text){
A paragraph with \strong{strong text}, \emph{emphasis} and \strike{struck text}.

\format(font-size: 14pt){Larger text.}
}
```

The fixed presentation commands each take one Content argument. Native formatting
uses `\strong{}`, `\emph{}` and `\strike{}`; local `\format(...){...}` supplies supported
typography properties, and two short forms each set one: `\underline{…}` is
`\format(underline: true){…}` and `\color((r: 200, g: 0, b: 0)){…}` is `\format(color: …){…}`,
its colour the subject. They take no other options. `\nobreak{…}` keeps its text on one line:
no line break and no automatic hyphen follow any of its characters, so `\nobreak{10 mm}` stays
together and `6\nobreak{ }p.m.` is a non-breaking space whose space still stretches; its body is
typed into like a format's. Strike draws one line through the struck text per line, from
the face's strikeout metrics, without changing glyphs or line breaks
([TEXT_DISPLAY](TEXT_DISPLAY.md#strike-rules)). The text properties `underline`, `overline` and
`color:` (any colour value: sRGB, CMYK, grey, Lab, a spot ink, a built-in, a name or a tint,
[QUANTITIES](QUANTITIES.md#shared-values); text with none is in the built-in black, K100, and
overprints) work the same way in `\format`, in a named style, in a library's and in generated
Content (Lua takes sRGB records): a line is drawn from the face's underline or ascender metrics, inherited until a nested
style clears it, and never changes glyphs or line breaks. `underline:` also takes a
[line](AUTHORING.md#drawn-shapes) (LANGUAGE_12 §5, §6): a paint, `underline: rust`; a `\let`
line's name; or a record of `paint`, `width` (a positive absolute Length) and `offset` (a signed
absolute Length, from the baseline down to the line's centre), `underline: (paint: rust, width:
1pt, offset: 2pt)`, and `dash` (positive lengths on and off from each run's left edge, an odd
list read twice, `[]` solid), merging by part with the underline it overrides, or with the face's
line in the text's colour where none is drawn; `true` is the face's line in the text's colour, and
`false` none. `overline` and `strike` take the same: `true` is the face's overline at its
ascender or its OS/2 strikeout, a line replaces it the same way (an offset above the baseline is
negative), `strike: (paint: rust, dash: [3pt, 2pt])`, and `\strike{…}` is `\format(strike:
true){…}`. Any other part, a `none` paint and a width that is not positive are refused at the
property; generated Content's lines stay Booleans.
`overprint: none | fill | stroke | both` says which of the text's paints print over what is under
them in the PDF, as a drawn shape's does: its glyphs' fill, or its `text-stroke`. Unset, text in
the built-in black (by default or named) overprints its fill and any other knocks out; `fill` or
`both` overprints any colour; `none` or `stroke` knocks out even the built-in black. It inherits
apart from the colour, so `\format(color: rust){…}` inside an overprinting style keeps
overprinting; text lines (underline, overline, strike) knock out whatever their text does; a
first line's style takes none. The screen shows no overprint
([LIVE_PUBLISHING](LIVE_PUBLISHING.md#print-colour)). `text-stroke:` strokes the glyphs'
outlines over their fill (LANGUAGE_12 §5, §6): `none`, a paint, a `\let` line's name or a line
record of `paint`, `width` (a positive absolute Length, 1pt where not written) and `join` (`miter`,
`round` or `bevel`, mitred where not written), merging by part with the stroke it overrides,
inherited until `text-stroke: none`; a paint left out is the text's colour, so
`text-stroke: (width: 0.5pt)` thickens black text in black. The pen is that width on the page,
centred on the outline, whatever the glyph's own horizontal scale or turn
([TEXT_DISPLAY](TEXT_DISPLAY.md#text-strokes)). Any other part, a Boolean, a gradient and a width
that is not positive are refused at the property; a library's styles take it as a document's
do, and a first line's style (problem 3087) and Lua take no `text-stroke` yet (generated text, a
drop cap and maths take it as any text does), and a shadow, a glow or a feather is not drawn
from stroked text (problem 3131). Text's `color` may be a gradient, named or in place: it spans
the box of the frame the text stands in (LANGUAGE_12 §12, "a gradient spans its object's bounding
box"; text's object is its frame, as InDesign spans a text frame), exactly as that frame's own
`fill:` of it would, each glyph filled with its part of it in PDF, SVG and the editor
([TEXT_DISPLAY](TEXT_DISPLAY.md#gradient-text)); Styles' Text color takes a gradient's name. A
line has one colour, so gradient text's underline, overline, strike and text-stroke each need a
paint of their own, a located refusal at the line, else at the colour. A library's styles take a
gradient colour in the library's own names, and Lua's `doc.color` and `doc.format` a `\let`
gradient's name (`color = 'tide'`), each printing as the same colour written in the document.
Unknown
properties and helper calls receive ordinary errors without changing source.
Stars and tildes are literal punctuation. Backslash escapes punctuation, except that `\-` is
a discretionary hyphen and `\--` two hyphens. Braces in text belong to a command's one body or a
script: a group of its own (`a {b} c`, or a second group after a body, `\strong{A}{B}`) is the
located syntax problem `BARE_GROUP` (problem 22), its bytes kept, and `\{` and `\}` write
braces ([GRAMMAR](GRAMMAR.md#prose-and-content)). In code (the root,
option lists, page and group bodies) `--` starts a comment anywhere on a line; in text
only a line that begins with `-- ` is one, so `Run tool --help` stays text
([GRAMMAR](GRAMMAR.md#comments-and-lua)).
Strings and opaque Lua chunks have their own escaping/comment rules.

### Blocks inside a paragraph

A blank line ends a paragraph, and nothing else does (LANGUAGE_12 §12). `\list`, `\verbatim`,
`\equation`, `\quote`, `\figure` and `\table` may stand inside a paragraph, among its lines or
within one line, the same either way (where a source line breaks never matters, P9); so may a
written `\page` or `\spread`, which the paragraph's text skips ([AUTHORING](AUTHORING.md)):

```litryn
\paginate(text){
The tide tables give three readings
\list{\item{high water,}\item{low water,}\item{the range.}}
and the harbour master posts them each morning.
}
```

The block is set where it is written, and the paragraph goes on after it: the text after it, with
no blank line between, takes no first indent and no space before, and neither its style's drop
cap nor its first-line style, which belong to the paragraph's start; the text before it keeps its
own spacing, and the paragraph's space after comes at its end. A block between blank lines
stands alone, and text after a block in a list item, quote, note or `\block` goes on in the same
way. `\heading`, `\block`, `\contents` and `\endnotes` do not sit inside a paragraph: the text on
the lines after one is a paragraph of its own, and a heading, contents or endnotes after text of
its paragraph, on its own line or an earlier one, or with text after it on its line, is refused
where it stands (LANGUAGE_12 §12: "text before one in the same paragraph is an error"); one
heading after another on the next line is fine, since the lines after a heading start a new
paragraph. For PDF tags the block is a sibling of the paragraph's text, and
the text after it is a paragraph marked continuing the text before the block (a `P` with the user
property `Continues`, [LIVE_PUBLISHING](LIVE_PUBLISHING.md)); after a block that begins its
paragraph it is laid out the same way, untagged, as there is no text before to continue. An
anchored visual (`\group(anchor: …)`) is no such block: the text after it is a paragraph of its
own. Text typed before and after the block is typed into in place, and the caret moves
across it as across any paragraph boundary.

### Scripts in prose

`^{…}` raises its text and `_{…}` lowers it (LANGUAGE_12 §12): `m^{3}`, `H_{2}O`, `2^{nd}`.
Anywhere else `^` and `_` are characters, so `tide_gauge.csv` stays as written. A script is set
once for its whole text and the face of each run, before lines are broken:

- **The face's glyphs** when its GSUB substitutes the nominal glyph of every character of the
  script (spaces and controls aside): `sups` for a superscript; `subs`, else `sinf`, for a
  subscript. The text keeps its size and baseline; the font placed the glyphs.
- **Synthesized** otherwise: 7/12 of the text's size (InDesign's default 58.3%), a superscript's
  baseline raised 1/3 of the text's size and a subscript's lowered 1/6, each an exact quantity
  (4/7 and 2/7 of the script's own size) materialized once. Its glyphs, underline and strike move
  with it.

Either way a script never changes its line's height: the line is measured from the script's
font at its own size, unshifted, as glyph offsets are (InDesign's baseline shift moves glyphs,
not leading). A PDF's text (what a reader searches and copies), running heads and contents
entries read the plain characters (`H2O`). A script holds no other: `a^{b^{c}}` is refused at the inner one ("a
superscript or subscript holds no other one"); nested scripts belong to maths. A tab, an inline
object or a drop cap inside a script is set as text around it is. Scripts are typed into, and
Backspace works at their edges, as in `\strong{…}`; Edit → Superscript (Ctrl/Cmd+.) and
Subscript (Ctrl/Cmd+,) make or remove one over a selection, and refuse inside the other kind.
An edit that would join a `^` or `_` to a `{`, making a script of a group, refuses.

## Root configuration and values

A document needs no configuration: without one it composes with the defaults (Tinos, 12pt,
en-US, fit-first, start alignment, no automatic hyphenation). At most one direct-root
`\document(...)` may name a document style, `\document(style: body)`, and hold `reading-order`; it
creates nothing. A named document style is an ordinary declared one, a library's included, and the
root of text inheritance: its text, paragraph and composition properties are the defaults every
paginate and story starts from, below its own style. Writing the document's language or
composition in the editor sets that style's option, or declares `\style(basic, …)` and names it
when the document names none; a library's style is the library's to edit. `\document(title: "…",
author: "…", description: "…", keywords: ["…"])` is the document's identity, written into its PDF
([AUTHORING](AUTHORING.md)), and `\document(cmyk-profile: "press.icc")` the ICC profile its CMYK
colours are in, a project file embedded in the PDF ([LIVE_PUBLISHING](LIVE_PUBLISHING.md#print-colour)). Duplicate/nested configuration and unsupported options
are refused.
[TYPOGRAPHY](TYPOGRAPHY.md), [PAGE_LAYOUT](PAGE_LAYOUT.md) and
[EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md) own admitted properties and bounds.

Values include quoted strings, booleans, quantities, percentages, symbols, records,
sequences and Content. These are shared value representations, not promises that
all consumers accept every form. Native schemas validate types, duplicates, ranges
and supported arithmetic. A symbol does not imply a module or reference resolver.
[QUANTITIES](QUANTITIES.md) specifies exact arithmetic and unit meanings. A number can also be
read through a [shared value](QUANTITIES.md#shared-values), `\let(margin: 0.75in)`, wherever the [value matrix](VALUE_MATRIX.md) says so.

## Commands and explicit computation

A command's subject comes first, without its name (LANGUAGE_12 §2): the name a declaration
declares (`\style(body, …)`, `\artwork(header)`, `\command(note, …)`, `\font("House Serif", …)`, `\use(house, …)`
and the id of a `\paginate`, `\page`, `\story`, `\frame`, `\heading` or `\figure`), the target of a
use (`\ref(intro)`, `\link(intro)`, `\contents(\heading)`), or the one value a command applies
(`\image("river.png", …)`, `\color(…)`, `\format(caption)`, `\block(caption)`, `\space(thin)`). The
subject has no name: `id:`, `to:`, `of:`, `file:`, `family:` or `library:` there is an unknown
option, located at its own bytes, and a second value without a name is refused.
A frame holding its own text, a `\paginate` and a `\page` need no id: `\paginate{…}` and
`\page(width: 6in, height: 9in){…}` are whole, and an id-less one is `@frameN`, `@paginateN` or
`@pageN` (in source order among the id-less ones of its kind), a name no source can spell, in the
editor and the SDK ([AUTHORING](AUTHORING.md#continuation)). A `\story` keeps its id, which its
frames are threaded by. `\group`,
`\image` and the drawn shapes have none: `\group{…}` is whole, `id:` on any of them is an unknown
option, and each is `#N`, its node in one revision, in the editor and the SDK
([AUTHORING](AUTHORING.md#the-page-tree)).

A declared command is called like any command, with its subject first, named inputs and at
most one body: `\note(warn, gap: 2pt){Text}`. Its meaning comes from its `\command`
declaration, not a parser-time schema: the signature is Litryn, read as data, and the braces hold
the Lua that implements it, with each input as a local and the call's text as `body`. A root
`\lua{...}` holds shared helper functions. Evaluation requires document consent, uses the shared
[Lua 5.1 contract](LUA_RUNTIME.md) and bounded native interfaces, and produces generated Content.
A returned Lua string is plain text, never reparsed source markup.

```litryn
\command(note, takes: inline){ doc.strong({body=body}) }

\paginate(text){\note{Caller-authored text.}}
```

[COMMANDS](COMMANDS.md), [LUA_RUNTIME](LUA_RUNTIME.md) and
[CONTENT_VALUES](CONTENT_VALUES.md) define signatures, constructors,
quotas, evaluation outcomes and provenance. A source edit never grants execution
consent. Generated/read-only content has no fictitious inverse editing operation;
only an independently proved current forwarded input can be edited visually.

`tokens`, `namespace`, `include`, `field` and `cite` have no native built-in role. They are
generic command names: declared and implemented commands work, while any other invocation
is unresolved. No citation lookup occurs. Old external source remains byte-exact. `\use` is the
one dependency declaration, below.

## Value admission by consumer

| Context | Current behavior |
| --- | --- |
| Root document style/composition | Closed native schemas accept their documented literal/record/quantity types; Lua values are refused without execution. |
| Local Style | The typography schema accepts documented literal values and exact numeric expressions; computed properties are refused. |
| Registered command arguments, also a library's | Binding accepts the command's declared typed literals, opaque authored Content references, and for colour, paint, outline and list inputs the calling document's names (COMMANDS "Declarations"). A Lua-valued call (`returns:` a number, length, percentage or angle) stands in a field the graph reads, its Lua run before the graph is built once the document is trusted, its arguments data no Lua computes (COMMANDS "Lua-valued options"); in a Content option or a text command's argument it is refused. |
| Root Lua setup | Zero or one direct-root island implements declared commands; it returns no value. |
| Reached nested Lua in document Content | Refused. Generation in the document flows through declared commands. |
| Explicit native Lua operation | A caller-selected Lua site can return a typed scalar, quantity, String or generated Content through the bounded API in LUA_RUNTIME. Parsing does not call it. |

Source-level `asset("x")` and similar constructor spellings are invalid value
syntax. This does not affect working Lua constructors such as `doc.text`,
`doc.content`, `doc.strong` or exact quantity constructors.

Inline maths is written `\( … \)` ([GRAMMAR](GRAMMAR.md#prose-and-content); see
"Maths" below). Otherwise there is no markup shorthand: equals signs, list
prefixes, greater-than signs, backticks and dollars are ordinary prose punctuation. Structure is native vocabulary, below. Old
files retain exact bytes and receive current diagnostics; they are never migrated.

## Maths

`\( … \)` sets maths in a line and `\equation(id, style){…}` on lines of its own. Inside both
the notation is a closed set of TeX's, read without executing anything; Litryn commands do not
apply inside. Letters are math italic (`h` is U+210E), digits upright; `\mathrm{…}` sets upright
and `\mathbf{…}` bold letters and digits. Greek is `\alpha` … `\omega` (italic), `\varepsilon`,
`\vartheta`, `\varphi`, `\varrho`, `\varsigma`, `\varpi`, and `\Gamma` … `\Omega` (upright).
Operators and relations have TeX's classes and spacing: `+ - * / = < > : , ; . ! ? ( ) [ ] |`,
`\pm \mp \times \div \cdot \ast \star \circ \bullet \cap \cup \wedge \vee \setminus
\oplus \ominus \otimes \odot`, `\le \ge \ne \equiv \approx \sim \simeq \cong \propto
\subset \supset \subseteq \supseteq \in \notin \ni \to \gets \leftrightarrow \Rightarrow
\Leftarrow \Leftrightarrow \implies \iff \mapsto \longrightarrow \uparrow \downarrow \ll \gg
\perp \parallel \mid \prec \succ \models \vdash`, and the symbols `\infty \partial \nabla
\forall \exists \emptyset \varnothing \hbar \ell \prime \angle \neg \top \bot \Re \Im
\aleph \triangle \ldots \cdots \vdots \ddots \backslash \colon`. `^` and `_` take one atom
or a `{…}` group (`x^2`, `a_{i+1}`); primes `f'` are a superscript. `\frac{a}{b}`, `\binom{n}{k}`
and `\sqrt[n]{x}` take two arguments, or one with an optional degree. Sums, products and
integrals (`\sum \prod \coprod \bigcup \bigcap \int \iint \iiint \oint`) and the operators
`\lim \max \min \sup \inf \det \gcd \Pr` take their limits above and below in an equation,
beside in a line, unless `\limits` or `\nolimits` follows; `\sin \cos \tan \log \ln \exp …`
are upright. `\text{…}` and `\operatorname{…}` set upright text, its spaces kept. The accents
are `\hat \bar \vec \dot \tilde`; `\left` and `\right` grow a delimiter (`( ) [ ] \{ \} |
\| \langle \rangle \lfloor \rfloor \lceil \rceil` or `.` for none) to what they enclose;
`\begin{pmatrix}` and `\begin{bmatrix}` hold rows of cells, `&` between cells and `\\`
between rows. The spaces are `\,` `\:` `\;` `\!` `\quad` `\qquad`, `\ ` and `~`.

Maths is laid out by TeX's rules with the OpenType MATH table of its face: by default the
release's maths face, STIX Two Math, which a host adds to its faces when the document holds maths
(`litryn compile --math-font FILE`; the editor supplies it). The text property `math-font` names
another, a declared family whose face has a MATH table, and inherits as `font-family` does:
`\font("Fira Math", file: "FiraMath-Regular.otf")` with `\style(body, math-font: "Fira Math")`,
or `\format(math-font: "Fira Math"){…}` for the maths inside it. Its face is the family's regular
one. `math-font: "STIX Two Math"` needs no `\font`: it names the release's face, which the host
adds (a family a document declares under that name is the declaration's face instead). It is refused at the maths
it would set when no `\font` declares the family or its face has no MATH table (problem 3154).
Lua's `doc.format{math_font = "Fira Math", …}` sets it as `\format` does, and `doc.math(s)` and
`doc.equation{s, …}` generate inline maths and an equation (CONTENT_VALUES), the same maths as the
source forms; a host adds the maths face to a document holding Lua as well. Script sizes, spacing,
fraction and radical rules, accents, limits and delimiters come from the face, every position
exact. A script after a single glyph tucks into its corner by the face's MATH kerns (OpenType
MathKernInfo: the base's corner and the script's facing corner summed at two heights, the least
taken). `\hat` and `\tilde` over a base wider than the accent take the widest of the face's
horizontal variants no wider than the base, so they stretch as TeX's `\widehat` and
`\widetilde` do (LANGUAGE_12 has no separate wide names); over a single glyph, and `\bar`,
`\vec` and `\dot` always, the accent keeps its own glyph. Inline maths is one object of its line,
which grows to hold its height and depth. It breaks across lines where TeX breaks it: after a
binary operator or a relation of its outermost list (as rules 5 and 6 of The TeXbook's Appendix G
leave them: a `-` after `=` is ordinary), when the item after it is no relation and some atom
follows it, with TeX's penalties, 700 after a binary operator (`\binoppenalty`) and 500 after a
relation (`\relpenalty`), squared into the line's demerits as `auto-hyphen-penalty` is
([EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md)); never inside a group, a script, a fraction, a radical,
`\left … \right` or a matrix, never in an `\equation`, never inside `\nobreak{…}`. The
operator ends the line and is not repeated on the next; the space after it is dropped at the
break, as TeX drops glue there, and the next line starts at the next atom. Unbroken, its pieces
stand exactly where the whole formula would. In a justified line (`align: justify`) the medium and
thick spaces of its outermost list stretch and shrink as TeX's glue does: plain.tex's
`\medmuskip` (4mu plus 2mu minus 4mu, beside a binary operator) and `\thickmuskip` (5mu plus 5mu,
beside a relation), which TeX sets between atoms in display and text styles only, and `\:` (or
plain's `\>`, a medium space) and `\;` (a thick one) written there. They take the line's change
in the same proportion as its word spaces (TeX's one glue ratio for the line), as their own term
beside word spacing; glyph scaling and letter spacing never reach maths. A group, script,
fraction, radical, `\left … \right` or matrix keeps its natural width, as TeX packs each such list
at its natural width, and thin spaces, `\!`, `\quad`, `\qquad`, `\ ` and `~` never change (TeX
gives `\ ` and `~` its text font's interword stretch, which Litryn does not: word spacing is a
paragraph's range, not a font's). A piece holds at most 255 such spaces; any after them stay rigid.
Lines that are not justified set every space at its natural width. An `\equation` is a paragraph of its own among its text's lines, set
in display style and centred in its column; `\\` breaks it into lines and `&` aligns them in
right-left pairs, as TeX's `aligned`. Equations are numbered only when their `numbering` asks
(`\style(for: \equation, numbering: arabic)`, or the option on one): the label `"({n})"`, at
the right of the column, vertically centred on the equation, which `\ref(id)` reads.

In a PDF each maths is a `Formula` element whose alternative text is its TeX source, and the
text layer reads that source where the maths stands, so copying or searching maths in the PDF
finds `x^2` as written (LIVE_PUBLISHING "PDF text layer").

On the page inline maths is an atom: the caret stops at its edges, typing beside it goes into
the text, Backspace or Delete beside it removes the whole construct. Broken across lines it is
still one atom for the caret and Backspace: no stop inside it, its start where the previous text ends and its end, one cell,
on the line where it ends. Its pieces on each earlier line are one region standing for the whole
maths: a click on its left part puts the caret before the maths and on its right part after it,
as on an unbroken one, and a selection holding the maths highlights it on every line. Left and
Right cross it whole; Up and Down never stop inside it. Its notation is edited in
Source. Edit → Insert inline maths writes `\(\)` at the caret (or around the selection), and
Insert equation writes `\equation{}` on an empty line.

Refused where written, inside the notation: a name maths does not have, an environment other
than `pmatrix` and `bmatrix`, or a Litryn command (problem 3150); a missing argument, an
unbalanced brace, a lone `\left`, `\right` or `\end`, a second superscript or subscript, or
nesting deeper than 48 (3151); `&` or `\\` in inline maths, or in an equation away from its top
level (3152). Maths with no maths face, or a character its face has no glyph for, is refused
where it stands (3153). Inline maths in a footnote, an endnote, a table cell, a heading or a
caption is set as in any paragraph. A heading's or caption's title carries its maths as notation,
so a contents entry, a running head and `\ref(id, show: title)` set it again, typeset in their
own text's size and `math-font` (a `math-font` refused there is located at the `\contents` or
`\ref`), each a `Formula` reading as its TeX where tagged; the plain text of such a title (what
bookmarks and search would read) is that TeX. An equation in a footnote, an endnote, a list item
or a quote is a block of its own there, indented with its item; a footnote's equations are
numbered after its text's, where its body is entered. Not set yet, refused where written: inline
maths in a prose script (and a title reference there whose title holds maths, at the `\ref`); an
equation in a heading, caption or prose script. Maths in an included
file is set from that file's own bytes, and a problem inside its notation is located there.

## Literal text

A literal group `[[...]]` (or `[=[...]=]`, `[==[...]==]`, … when the text itself
contains `]]`) supplies exact text at a command input or as a value. Nothing inside
it is markup: commands, comments, braces and backslashes are ordinary characters.

```litryn
\format(font-size: 14pt)[[Write \strong{bold} and -- comments literally.]]

\heading(level: 2)[=[Why ]] needs a level]=]
```

`\verb{...}` (inline) and `\verbatim{...}` (block) are native reserved commands
that need no setup. Each takes no options and exactly one literal body: a braced body
read literally, in which braces only nest and commands, comments and backslashes are
data, or a literal group `[[...]]` for text whose braces do not balance. `\equation{...}`
reads its body the same way (see "Maths"). Inside `\verb` every space and tab displays as one exact
space and a line ending as an ordinary space. A verbatim block may stand inside a paragraph,
which goes on after it ([blocks inside a paragraph](#blocks-inside-a-paragraph)), but not inside
a formatting command; its spaces, line endings and blank lines display exactly, the
line endings as forced breaks inside one paragraph, and each tab is a tab aligned by the
paragraph's stops (every `tab-size`, by default four spaces; see "Tabs"); it is never justified,
hyphenated, expanded, tracked or protruded. It may be indented in the source (LANGUAGE_12 §12,
"Verbatim"): the indentation its lines share, the longest run of spaces and tabs, byte for byte,
that begins every line holding anything else, is not shown (a line of only spaces and tabs loses
as much of it as it holds), and neither is a last line of only spaces and tabs, the closer's own
indentation, with the line ending before it. The bytes never change: what is not shown stays
mapped to its source as suppressed space, so a caret never stands in it. A native edit in a
`\verbatim[[…]]` payload (the session's literal plan; the editor's own pane edits listings in
Source) keeps what it shows exact: a line ending typed there takes the shared
indentation, as does text typed on a line holding less, and Backspace at a line's start or Delete
at its end joins the two lines with the indentation between. Appearance comes from `for: \verb` and
`for: \verbatim` styles ([named styles](#named-styles)); otherwise both use the surrounding
font. Inside `\verb` a tab displays as one space.
Neither name can be declared, and no `doc` constructor exists for them; the rest of this
vocabulary has [generated forms](CONTENT_VALUES.md#generated-native-vocabulary).

```litryn
Run \verb[[tool --help]] for options.

\verbatim[[
local function greet(name)
    return "Hello, " .. name
end
]]
```

Lua commands receive a literal input as ordinary Content and a literal value as a
String (`\say(text: [[a "quoted" \n]])`). Outside `\verb` and `\verbatim`, the
payload's spaces and line endings display like ordinary prose whitespace, and a
blank line inside it never splits the paragraph. Visual typing inside a literal body
is refused for now, and a paragraph containing a literal input is edited in Source. [GRAMMAR](GRAMMAR.md#literal-groups) owns the
exact delimiter and line-ending rules.

## Native headings

```litryn
\heading(intro, level: 1){Recoverable writing}
A paragraph may follow on the next line.
```

`\heading` is a native reserved command; it needs no document setup or Lua.
Its subject is its id, a Symbol naming it for references, written first without a name
(`\heading(intro){…}`). Options: `level:` an exact integer 1–6 (default 1),
`numbering:` and `start:` ([numbering](#numbering-logical-order-and-the-outline)), `style:` and
`contents:`. Unknown, duplicate or wrongly typed options, an
out-of-range level, an empty body, a blank line inside the body, text on the same
physical line, and a heading inside a presentation scope (`\strong`, `\emph`,
`\strike`, `\format`, another heading) are refused with the heading as the located
subject. Prose on adjacent lines forms its own paragraphs; a blank line is not
required. The body is one inline paragraph of ordinary formatted prose and is
edited visually with the same proof as a `\format` body.

Level, id and numbering are semantics. Appearance comes from `for: \heading` styles,
`\style(for: \heading(level: 2), …)` for one level and `for: \heading` for all, the more
specific first. The native heading look fills, per property, what they leave unset, like a
built-in style below every declared one: bold, an exact size factor of the inherited size (2,
3/2, 5/4, 9/8, 1 and 1 for levels 1–6), keep-with-next, and the native heading spacing. Restyling never changes a heading's level, id or
outline role. `\command(heading){...}` refuses because the name is reserved;
generated Lua Content uses the separate `doc.heading` constructor
([CONTENT_VALUES](CONTENT_VALUES.md#native-heading-content)) with the same defaults.

## Named styles

`\style(name, base: other, …)` declares a reusable bundle of properties, written flat as its own
options: `\style(caption, for: \caption, base: body, font-size: 9pt, italic: true, leading: 11pt,
space-after: 4pt, composer: line)`. One registry names every property and the owner that reads
it: text (`font-family`, `font-size`, `language`, `font-weight`, `italic`, `underline`,
`overline`, `strike`, `color`, `tracking`, `math-font`, and the OpenType properties below), paragraph (`leading`, `space-before`, `space-after`, `break-before`,
`keep-with-next`, `orphans`, `widows`, `start-indent`, `first-indent`, `end-indent`, `tab-size`,
`tab-stops`, `drop-cap`, `drop-cap-letters`, `drop-cap-style`, `first-line-style`), composition (`composer`,
`objective`, `align`, `hyphenate`, `word-spacing`, `glyph-scaling`, `letter-spacing`,
`protrusion`, `scoring`) and the paragraph box (`fill`, `stroke`, `corner`, `inset`, `box-width`). A repeated or
unknown name is a located error in the declaration. A style sets properties only (LANGUAGE_12 §6 "Option classes"): an identifying option (a heading's `level`, a list's `kind`) is written on the element and named in `for:`, and an element-only one (`id`, `x`, `y`, `width`, `height`, `area`, `through`, `anchor`, `alt`, `layer`, `file`, `start`, `header-rows`, `footer-rows`, `column-widths`, `style`, `to`, `of`, `show`, `which`, `from`, `contents`, `depth`, `page-numbers`, …) on the element alone; a style setting either is problem 3167, located at the option (`base:` builds on another style). Declarations share one namespace (LANGUAGE_12 §12 "Names"): a `\let` value (an outline among them), a named style, an artwork, a command and a `\use` named alike are problem 3168 at the later declaration. The justification ranges `word-spacing`,
`glyph-scaling` and `letter-spacing` are records of `min`, `desired` and `max` that merge by part:
every line, justified or not, is set at the desired values, and a justified line adjusts between
min and max; a merged record keeps min ≤ desired ≤ max ([EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md)).
`word-spacing: (desired: 90%)` sets every word space at 90% of its natural width.

`break-before` is `none`, `column`, `frame`, `page`, `left` or `right`: the last two start the
paragraph on the next left or right page, after one blank page where the next page is of the other
side, and need a binding (problem 3175; [AUTHORING](AUTHORING.md), side breaks). A page that a
`page`, `left` or `right` break opens takes its paginate's `first:` decorations. A break ends a
`keep-with-next` chain: the paragraph before a break keeps nothing with it and stays where it
ends, so a heading before a chapter title that starts a page stays on its page. A break before a
list item takes the item's marker with it.

`space-before` is dropped at the top of a column, frame or page (LANGUAGE_12 §7), except after
an explicit page start: on a paragraph with `break-before: page`, `left` or `right`, and at the top of a paginate's
first page, since a paginate starts on a new page; so chapter openers keep their space. A column
or frame break drops it, as do a paginate's later columns and pages. A paragraph box's top inset is inside
the box and stays. No spacing crosses a column's end: what does not fit is cut, and the next
paragraph starts at the next column's top ([LIVE_PUBLISHING](LIVE_PUBLISHING.md)).

**Column rules** (LANGUAGE_12 §5). `column-rule:` on a `\frame` or a `\paginate` is a line in each
gutter ([AUTHORING](AUTHORING.md#paginate-and-page-order)); tables keep their own.

**Balanced columns** (LANGUAGE_12 §5). `column-balance: true` on a `\frame` or a `\paginate`
(false when omitted) sets the columns of the frame holding the text's last line, a paginate's last
page, to an even height: the least at which the ordinary flow, with each of its columns cut to
it, keeps every line in the frame and moves no line before it. Only with nothing overset; the
lines keep their breaks, and the spacing rules above, column breaks, a short paragraph's drop cap,
`orphans`, `widows` and `keep-with-next` hold at that height; each column's footnote area stands at
the foot of that height, which holds the column's text and its notes. A balanced frame's columns share one
measure (its column width rounded once). A frame of one column, or one not holding the last line,
is unchanged, and the page count never changes ([LIVE_PUBLISHING](LIVE_PUBLISHING.md)).

The paragraph box (LANGUAGE_12 §6) is set on a paragraph's style or as a `\block`'s own options,
the block's first, then its style, then its `for:` styles, each property on its own; it never
inherits, and a block draws its box round every paragraph inside it. `fill`, `stroke` (a line or
a record of edges: paragraph rules) and `corner` read as a frame's; `inset` is a length or a
record of top, right, bottom and left whose left and right parts narrow the lines and whose top
and bottom parts are space inside the box; `box-width: column | text | <length>` sets the box's
width only. Adjacent paragraphs with the same box share one ([AUTHORING](AUTHORING.md#the-paragraph-box)).

The OpenType properties (LANGUAGE_12 §6) ask the face for its alternate glyphs: `caps: normal |
small | all-small`, `figures: default | lining | oldstyle`, `figure-spacing: default | proportional |
tabular`, `ligatures` (true by default), `discretionary-ligatures`, `kerning: metrics | none`,
`fractions`, `ordinals`, `swash` (Booleans) and `stylistic-sets: [1, 3]` (numbers 1 to 20). Each
sets only its own features (`smcp`/`c2sc`, `lnum`/`onum`, `pnum`/`tnum`, `liga`/`clig`, `dlig`,
`kern`, `frac`, `ordn`, `swsh`, `ss01`...`ss20`) over what it inherits, so `\format(caps: small)`
inside an oldstyle paragraph keeps the oldstyle figures. They are shaping inputs: a face without
a feature shapes as before. Pending: `caps: all` (a change of letters), `kerning: optical`,
`features: ["tag"]` and small capitals synthesized for a face without them. Lua's `doc.format` takes
each as source spells it (`caps = 'small'`, `stylistic_sets = {1, 3}`; LUA_RUNTIME).

`tracking` (LANGUAGE_12 §6) is fixed letter spacing, an em length of the text's own size:
`\style(title, tracking: 0.1em)`, from `-0.1em` to `1em`, kept exact and resolved against each
run's size, so `\format(font-size: 2em){…}` inside tracked text spaces its letters twice as far.
Zero, `0em` (or a zero length of any unit), is none. Any other absolute length, a number or a value
outside the range is refused, located at the value. The spacing follows each cluster but a word space (U+0020), a tab and a drop cap's letters,
and not its line's last tracked cluster, so neither edge of a line takes any and a centred line
stays centred; a word space takes none itself, the letter before it does. It is never inside a
cluster: a base letter and its marks, or a ligature, take one amount. A right-to-left cluster's
spacing stands on its left, after it in reading order. It is in every width line breaking
measures, so tracked text breaks where its wider (or, negative, narrower) lines say, and it is
its own contribution in glyph geometry: word-space justification, `glyph-scaling` and
`letter-spacing` never scale it. A change of tracking splits shaping runs like any text property,
so kerning does not cross it. The caret between two tracked letters stands after the first's
spacing, before the next letter, and a selection covers the spacing between the letters it holds.
Lua's `doc.format{tracking = 0.05 * em, …}` is the same property, in the same range.

`for:` makes a style the default for matching elements (LANGUAGE_12 §6): `\style(for: \caption,
font-size: 9pt)`. A style needs a name, `for:` or both. The selector names `\heading`, `\list`,
`\caption`, `\link`, `\verb`, `\verbatim`, `\contents`, `\quote`, `\figure`, `\footnote` or `\endnote` and only the options that identify an
element: a heading's `level`, a list's `kind` and `level`. Specificity is how many it names; the
more specific style wins per property. At equal specificity the document's styles beat a
library's and a later `\use`'s beat an earlier one's; within one of them a style built on another
(`base:`) refines it, and two otherwise unrelated styles setting one property on one element are an
error there. An element's own options come first (LANGUAGE_12 §6 resolution step 1): any
property of the registry written on a `\heading`, `\list`, `\item`, `\caption` or `\quote`
(`\heading(level: 1, align: center, tracking: 0.05em){…}`), and text properties on a `\link` or a
`\verb`, each read as a style's is. Then its own `style:`: `\heading(level: 2,
style: appendix){…}`, and likewise on `\link`, `\caption`, `\verb`, `\verbatim`, `\contents`,
`\list` and `\item`, names one style (`library.name` for a library's) that comes before every
`for:` style per property and never ties with one; what it leaves unset still comes from them,
and a heading's native look fills the rest. A heading's, item's, caption's or quote's composition
comes from its most specific style's chain, with its own composition options over it. A name no style has is located there. A style
applied by `\format(name)` or `\block(name)` reaches a nested element only as inherited text,
so its `for:` styles still win. Paragraph properties inherit the same way (LANGUAGE_12 §6,
resolution step 4): what a paragraph's own options, its style and its `for:` styles leave unset it
takes from the enclosing text element, a `\block`, a list or a quote, and at the root from the
document style. So `\document(style: body)` with `first-indent: 1em` or
`baseline-grid-align: true` reaches every paragraph, and a `\heading` inside `\block(body){…}`
takes the block's leading and spacing where its `for: \heading` styles set none. Every paragraph
property inherits (leading, spacing, breaks and keeps, indents, tab stops, drop caps, `split`,
`span`, `baseline-grid-align`) except `first-line-style` and the paragraph box, which never
inherit; a list item's start indent adds to its list's. `for: \figure` sets counter options only. Each property
inherits independently through `base`, nearest declaration first. Editor commands write and
remove these options in place: a new one follows the subject, and a removed one takes its own
comma.

**Object styles** (LANGUAGE_12 §6). A frame's, a drawn shape's (`\rectangle`, `\ellipse`,
`\line`, `\path`, `\union`, `\intersect`, `\subtract` and a declared outline written as a
command), a group's, and in a page's or an artwork's tree an image's and an artwork's use's
`style:` names its object style, and `\style(for: \frame, …)` (likewise `for: \rectangle`, …,
`for: \group`, `for: \image`; a drawn outline is matched as `\path`) styles every one.
Per property an object takes its own option, then its `style:` through its `base:` chain, then
its `for:` styles, a later declaration first; one built on another refines it, and two others
setting one property on one object are problem 3169, located at the object.
An object style holds the options the object has: `fill`, `stroke` (a line or edges) and
`corner` for frames and drawn shapes, a frame's `inset` (one length), `columns` and `gutter`,
a drawn shape's `overprint` (the text property's name, read for the shape as its own), a group's
`opacity`, `blend`, `shadow`, `glow` and `feather`, and the wrap options `wrap`, `wrap-gap` and
`wrap-side` of a drawn shape, a group, an image and a use (an image's and a use's only object
properties: a leaf and an instance take no effect), each value checked where the object is read and refused
at the style's value; a styled `wrap` on an object that wraps nothing (outside a page's or an
artwork's tree, a frame) is ignored, and a styled `wrap-gap` or `wrap-side` applies only beside a
`wrap`, the object's own or a style's (the object's own `wrap: none` turns a styled wrap off);
what an object lacks is ignored there (a warning once the warning channel exists), so one style
may serve paragraphs as their box and frames as their object style: `\style(callout, fill: sand,
inset: 3mm)`. A frame never passes text properties to its text. A `style:` naming no style is
problem 3170. Pending: `for:` an artwork's name, `style:` on an image or a use written in text,
`for: \cell` and a figure's object style, a
frame's `vertical-align`, `first-baseline` and column rules, inset records on frames, and a
library's object styles (a `\use`d style gives an object nothing yet).

## Inline and paragraph scope

`\format(...){...}` only ever contributes text properties inside a paragraph, whatever its
options: `\format(caption){...}` applies a named text style. `\block(...){...}` is the
one explicit paragraph scope: it establishes block boundaries, and its subject, a style name
written first (`\block(caption){...}`), applies the style's text and paragraph defaults, and its
paragraph and composition properties and its box are its own flat options, before its style's
(`\block(caption, hyphenate: false, start-indent: 6mm){...}`). Adding
or removing an option never changes structure. Paragraph and composition properties on `\format`
are refused, located at the option. Both require a current `\style` for any name they use.

**Tabs** (LANGUAGE_12 §4). `\tab` is a tab character: the text after it starts at the next stop,
measured from the line's content start (after any indent). A paragraph's stops are its
`tab-stops`, increasing positive lengths (`tab-stops: [30mm, 60mm]`, at most twelve; problem 3078
otherwise), then every `tab-size` (a positive length; by default four spaces of the tab's own font
and size). A stop may be a record, `(at: 60mm, align: end)`: with `align: end` the text after the
tab, up to the next tab or the line's end, ends at the stop, with `align: center` it is centred on
it, with `align: decimal` its first full stop stands at the stop (a number without one ends
there), and `at: end` (last) is the line's end, so `tab-stops: [(at: end, align: end)]` sets a price at
the right. A record's `leader: ". "` fills the gap a tab opens before that stop with its text
repeated, set in the tab's own font, size and colour: as many whole repetitions as fit, on a grid of
the leader's width counted from the line's content start, so the leaders of successive lines line
up, and the rest of the gap stays empty. A leader is one to eight bytes of text on one line, with
no tab or other control character (problem 3078 otherwise). It is paint: the tab keeps its one
caret stop and its width, and the text around it does not move; a tab ending a line draws none,
and a leader the tab's font cannot set is not drawn. Both are paragraph properties of a style or a
`\block`. Ordinary spaces on either side of a `\tab` merge into it; a line may break after a tab,
and a tab ending a line takes no advance. A line holding a tab is measured whole, never from the
fast index. A tab typed into ordinary source stays a space, as it always was; inside `\verb` it
displays as one space, and inside `\verbatim` it is a tab. Pending: tabs in right-to-left
paragraphs (refused, located at the tab, with a generic message).

**Indents** (LANGUAGE_12 §4). `start-indent` narrows a paragraph at its start edge and
`end-indent` at its end edge, every line; `first-indent` is added to the start indent of the
paragraph's first line alone: `first-indent: 6mm` for a book's indented paragraphs,
`start-indent: 12mm, first-indent: -12mm` for a hanging indent. Start and end are logical: in a
right-to-left paragraph the start edge is the right one. Each is an absolute length;
`start-indent` and `end-indent` are zero or more and `first-indent` is signed (problem 3080
otherwise, located at the value; `em` is refused there as anywhere outside text). A first line never starts before the start edge: a paragraph
whose first indent is more negative than its start indent (after a list's items have added
theirs) is refused where it stands. The first line has its own measure, so justified, centred
and end-aligned first lines fill and align within what its indents leave; only the paragraph's
first line takes it, not the line after a `\newline` or a column break. A list's marker stays at
its item's start indent, before a first line moved by the item's first indent. A paragraph with
a drop cap takes no first indent (its cap stands at the start edge). The indents are paragraph
properties, set where `start-indent` is: on a `\block` or another element itself, the style it
names, its `base:` chain, or a `for:` style (a list's items take their list's), and like every
paragraph property
they inherit from the enclosing text element and the document style. Pending: `em` indents (refused,
as for `start-indent`).

**Drop caps** (LANGUAGE_12 §4). `drop-cap: 3` on a paragraph's style sets its first letter three
lines deep (1 to 10 lines; absent, none). `drop-cap-letters: 2` takes that many grapheme clusters
(1 to 8, by default 1) of the paragraph's first word: the cap stops before a space, tab, line break
or anything not text, and leading spaces are passed over. Its size is set so that its cap height,
in its own face, runs from the text's cap height on the first line down to the baseline N - 1
lines below, a line being as high as a line of the paragraph's text (its leading, or the text's
font where that reaches further); a face without an OS/2 cap height counts as 0.7 em. The cap
stands at the paragraph's start edge on that baseline, whatever the alignment; the first line
holds it, and lines 2 to N start after its advance and are narrowed by it (there is no gap
option); its fonts never make a line taller. A paragraph shorter than its cap still takes N
lines, so the next starts below the cap, and the cap's lines never split across a column, frame
or page: the paragraph moves on instead. `drop-cap-style: capital` names a declared style whose
text properties (family, weight, italic, colour, OpenType features) the cap letters take over the
paragraph's text; its size is ignored. The cap letters stay ordinary text: their caret stops stand
at the cap's edges, typing before them or deleting them makes the next letter the cap, and no
line breaks inside the cap or at a discretionary break in its word. Its letters take no glyph
scaling, letter spacing or protrusion. Lines and letters out of range are problem 3079, located
at the value; a `drop-cap-style` naming no style is refused at that name. Pending: caps in
right-to-left paragraphs (refused, located at the cap, with a generic message), and the caret's
height at the cap, which is its first line's.

**Split paragraphs** (LANGUAGE_12 §4). `split: 2` on a paragraph's style sets its lines in two
lanes side by side in its column (2 to 16 lanes; absent, none), `split-gutter` apart: a
nonnegative length or em, an em being the paragraph's own font size, 1 em when omitted. A frame's
gutter never applies: a frame passes no text properties. The lanes share the narrowest column of
the paragraph's thread less the gutters, over their count, rounded down to the layout unit, so
every lane has one width wherever the paragraph stands and its line breaks do not depend on where
it is; each lane sets the lines as a column of that width would, the paragraph's start indent and
its box's side insets and its indents included. The lines fill the lanes in order, the first lane first, each lane
taking lines while they fit, to the least height that holds them all (its band); the next
paragraph starts below the band. A split paragraph that does not fit in the rest of its column
fills its lanes to the column's end and goes on at the next column's top, where its remaining
lines are split again to their least band. A lane is no column break: `orphans` and `widows`
count a column's lines across its lanes, and `keep-with-next` and `break-before` apply to the
paragraph as to any other; its before-space and after-space stand above and below the band. A
paragraph box paints across the whole column, from the band's top to its bottom, in each column
the paragraph's lines stand in; each line's box (for selection and hit testing) is its lane, as
high as the band. In a right-to-left paragraph the first lane is at the column's right. In a
balanced frame (`column-balance`) a split paragraph is placed by the same rules at each trial
extent. Indents apply in every lane as in a column of the lane's width: the start and end
indents to every line, the first indent to the paragraph's first line alone, which stands in the
first lane. Lanes out of range and a gutter that is no nonnegative length or em are problem 3081,
located at the value. Refused at the paragraph: a split paragraph in a thread whose frames'
columns differ in width (exactly, before rounding), lanes and gutters wider than the narrowest
column, and text outside frames (problem 3082); a split paragraph with a drop cap, and a split
list item or marker, and a split paragraph in a table's cell (problem 3083). Headings may be split.

**Spanning paragraphs** (LANGUAGE_12 §4). `span: all` on a paragraph's style sets it across every
column of the frame it stands in; `span: 2` (2 to 16) across that many, all of them in a frame of
fewer, from the start edge: the first columns, or in a right-to-left paragraph the last. Absent,
a paragraph stands in a column. A frame's text is set in bands made as it is composed: a band is
either the frame's columns or one span region, from the band's top down. A paragraph of another
span than the band holding it closes that band and starts a new one below it: a band of columns
closes balanced, at the least height at which its columns hold its lines with the rules of
`column-balance` (so the text reads down each column to the span), and a span band closes below its
last line. The next band runs from there to the frame's foot. Consecutive paragraphs of one span
share one span band. A spanning paragraph keeps its own `space-before` and `space-after`: its
before-space stands below the band above it, where it is no column top; the band of columns below
a span drops before-space at its column tops as at any column top. Each spanning line is as wide as
its span (the narrowest such span of the thread's frames) and breaks at that width; the rest of a
`span: 2` band beside it stays empty. A spanning paragraph that does not fit in the rest of its
frame goes on spanning at the next frame's top. `keep-with-next` does not reach across a band
change: a chain ends where the span changes. The last band of a frame is balanced only by
`column-balance`, in the frame holding the text's last line; every band closed by a span balances,
also when the span starts a page (`break-before: page`): the band closes balanced on its page and
the span stands at the next page's top, keeping its before-space as after any explicit page break.
In frames that all have one column a span does nothing. A span out of range is problem 3084,
located at the value. Refused at the paragraph: a spanning paragraph in a thread whose frames
differ in column count, column width or gutter (exactly), or text outside frames (problem 3085);
a spanning paragraph that is split or has a drop cap, a spanning list item or marker (also in a
spanning table's cell), and a paragraph of a table, in a cell, whose own style spans other than
its table (problem 3086). A table not spanning stands in a band of columns like any block, a band
holding a table closing unbalanced; a table with `span` (`all`, or 2 to 16 columns from the
first) stands, with its caption (whatever the caption's own span), in a span band, its columns
resolved against the band's measure, and breaking it goes on spanning in the next frame. Headings may span; indents
apply within the span. Column rules (LANGUAGE_12 §5) do not exist yet; when they do, they stand in
bands of columns only.

**First-line styles** (LANGUAGE_12 §4). `first-line-style: opening` on a paragraph's style sets the
text of the paragraph's first line, as composition breaks it, in the declared style `opening`, as
CSS `::first-line` does: its `font-family`, `font-size`, `font-weight`, `italic`, `color`,
OpenType properties and `tracking` (its paragraph properties are not read) stand between the
paragraph's text and the formatting inside it, so an `\emph` word on the first line stays italic, and a relative size inside resolves
against the first line's. The style changes how wide the line's words are, so
the line is chosen first-fit: it ends at the last word end, up to the first `\newline`, whose text
set in the style fits the first line's measure (its indents counted) with the justification
range's shrink, and the rest of the paragraph is composed as usual from there, by the paragraph's
composer (paragraph-wide or line by line alike). A first line too narrow for even one word ends at
the first. Automatic hyphenation never ends it (it hyphenates within one face, and the word's rest
after the first line is set in the paragraph's text); an authored `\-` does, its hyphen in the
first line's style. A first line ending at a `\newline` styles the text before it. The caret stands on the
styled glyphs; the source holds no formatting, so editing the text moves the styled line with
it. With a drop cap the cap letters take their own style (over the first line's) and the rest of
the first line the first line's. A list's items take their list's first-line style (`for:
\list`); a marker keeps its own. Right-to-left paragraphs work the same way. A name that is no declared style is refused at that
name; a style that sets none of those text properties, or sets `language`, `underline`,
`overline` or `strike` (which would change the breaks or draw lines the first line does not take), is problem
3087, located at the `first-line-style:` value. The first line's measure is the narrowest column of
the paragraph's thread (less its indents), as lanes and spans are measured, so that the line fits
wherever the paragraph lands; a split paragraph's is its lane's, a spanning one's its span's, a
table cell's the cell's. Pending: automatic hyphenation at the first line's end where the style
keeps the face.

**Baseline grid** (LANGUAGE_12 §4). `\document(baseline-grid: 12pt)` lays grid lines that far apart
down every frame, from the top of its columns (after its inset), the first
`baseline-grid-start` below it (zero when omitted); both are absolute lengths, the grid positive,
the start from zero, each written at most once and, like `\document`'s other options, read before
any shared value, so a `\let` name is not one. A paragraph whose style sets
`baseline-grid-align: true` (a Boolean, false when absent) stands on it: each of its lines, placed
where it would stand, moves down until its baseline is on the next grid line, so a leading that is
no multiple of the grid takes the next whole number of grid steps, and space before and after a
paragraph, headings in other sizes and a column's top all land the next line on the grid. The lines
of every column of a frame are measured from one top, so they stand level across the gutter. A
grid line no more than 2⁻¹⁶ inch above a line's baseline still takes it, so a leading and an
increment each rounded once to the layout unit (a 12pt leading on a 6pt grid) never skip a step;
a line never stands above its column's top. An unaligned paragraph keeps its leading from where it
starts; the aligned paragraph after it returns to the grid. Balanced columns (`column-balance`)
balance with their lines on the grid; a spanning paragraph's band measures the grid from its
frame's columns' top, as the band of columns below it does; a split paragraph's band starts where
its first line's baseline meets a grid line and its lanes keep their leading from there; a drop
cap's first line and the line after its cap are on the grid, the lines beside the cap at the cap's
pitch from the first; a table's cells keep their leading (the paragraph after a table returns to
the grid), and so do its rows repeated after a break, which stand where the rows written do from
their part's top or last row, a continuing part's first row right below its repeated header rows; a list's marker stands with its item's line. The grid needs frames: text in no frame,
and the overset text past the last one, keep their leading. `baseline-grid-align` is a paragraph
property: set on the document style it reaches every paragraph, and a style can turn it off. A
grid that is no positive length, a
start that is no length from zero and an alignment that is no Boolean are problem 3088, located at
the value.

`\quote{…}` is a block quotation: a paragraph scope whose paragraphs, typed into, deleted in,
broken, joined and formatted like a `\block`'s wherever the quote is written,
take `for: \quote` styles and its own `style:`. Like a list item it indents its paragraphs by a
step, 0.25in unless a style sets `start-indent`, added to an enclosing item's, and it may stand
among a paragraph's lines. It holds paragraphs; lists and headings inside it are refused, as they
are inside `\block`. In PDF it is a `BlockQuote` holding its paragraphs.

## Lists

```litryn
\list(kind: numbered, start: 3){
\item{Unpack the release.}
\item{Run it.
\list{\item{A nested point.}}}
}
```

`\list` holds only `\item` children and layout whitespace (spaces, tabs and line breaks, so its
items may share a line), and stands in story, block, item or
note Content, also inside a paragraph, which goes on after it
([blocks inside a paragraph](#blocks-inside-a-paragraph)). `kind:` is `bulleted` (the default) or `numbered`, and `start:` a whole
number (default 1). Nesting is bounded at eight levels. An item's body is block Content:
paragraphs, nested lists, listings and figures, but no heading. Markers are generated,
read-only, hang in the indent and take no block extent. An item may open with a nested list,
`\item{\list{\item{…}}}`: each marker hangs at its own item's indent, and both stand on the
nested item's first line, one baseline, after that nested item's `space-before` alone. Item text is direct authored text.
An item takes its list's styles, `\style(for: \list(kind: numbered, level: 2), …)`, with `level`
its nesting depth: they supply appearance and its `start-indent` (exact, default 0.25in, added
to the enclosing item's). Before them come, per property, the item's own options and `style:`
(`\item(italic: true){…}`), then its list's (`\list(kind: numbered, style: steps){…}`); a list's
style also numbers its items, before any `for: \list` style's `numbering:`. `marker:` (LANGUAGE_12
§6, a string of 1 to 15 bytes) replaces a bulleted item's bullet, and `marker-gap:` (an absolute
length of zero or more, 6pt unless set) is the space from the marker's end to the item's text,
for numbered items too: `\style(for: \list(kind: bulleted), marker: "–", marker-gap: 4pt)`.
They are paragraph properties of the items, set on the list, its style or its `for:` styles;
`marker` never inherits into a nested list. Otherwise problem 3172. Outline → **Marker** and
**Marker gap** write them on the `\list` at the Source caret. Pending: `marker-gap` in `em`
(LANGUAGE_12's default is 0.5em; 6pt stays until the maintainer's rebaseline) and an item set in
lanes (`split:`), refused in a list. An indented paragraph uses its
authored composer at its own narrowed measure; a generated marker is always one line.

## Links and references

`\link("https://example.org"){text}` and `\link(intro){text}` take exactly one
target, an address that names its scheme or an id, around inline prose whose text stays directly editable; a `for: \link` style
supplies appearance and never changes what the link does. In PDF both are
[real annotations](LIVE_PUBLISHING.md#pdf-links), and `\ref` is one too.

`\ref(intro)` is generated text resolved before layout: the target's formatted label when it
has one ("1.2", "Figure 3", "Chapter II"), otherwise its title. `show: number` shows only the
number, the label without its format's text (from its first placeholder to its last: "II" of
"Chapter II", "2-1" of "Fig. 2-1"), and `show: title` the title; `show: label` is the default.
Generated text is read-only and never reparsed as markup.

**Page references.** `\ref(intro, show: page)` is the label of the page its target's first line
was set on, in that page's numbering ("4", "iv", "A-4"). It may stand in any text. The number is
part of the text it stands in, so it can move what it points at: the publication is composed, every
target placed, and composed again while any page reference read a page other than its target's,
at most four times (LANGUAGE_12 §12). The first composition reads `1` for every page reference,
never what an earlier publication found, so the same source always gives the same pages whatever
edits led to it. Text that reads no page is composed once. References that have not settled after
four compositions are an error at the first one in source order ("this page reference has not
settled after four passes", problem 3077), which blocks output; the editor shows it there. A target set on no
page (overset) shows `?`, and a missing one `[missing: name]`. Headings and figures are targets;
the page of a frame (`\ref(frame-id, show: page)`) is pending. **Edit → Insert page reference…** inserts one
at the Source caret.

**Running heads.** With a heading kind as its subject, `\ref(\heading(level: 1), show: title)`
(or `\heading` for any level) is the heading of that kind current on the page of the repeated
text that holds it: an artwork's frame text, painted by a decoration or a use. `which: first` or
`which: last` is the first or last such heading on the page; without `which:`, or with none on
the page, it is the last one on an earlier page, the last in reading order when several are.
`from: notes` names the paginate or story whose headings are read; by default a paginate's page
reads that paginate's (a page written in its text too), and any other designed page every text
owner's. Where no heading qualifies, as on a page before the first heading, it shows nothing.
It is resolved after the text owners are laid out, from where each heading's first line was set,
and recomposed whenever an edit moves a heading to another page, renames it or renumbers it. In
a text owner's own text (a paginate's, a story's or a frame's) it would make pagination depend on
its own result, so it is refused there, located at the heading kind, until it settles as page
references do ([ROADMAP](ROADMAP.md) F6); `which:` and `from:` on a reference to an id are refused at
the option. Decorations → **Insert running head** writes one at the end of an artwork frame's
text ([AUTHORING](AUTHORING.md#decorations-and-pages-of-their-own)).

A reference's target is its subject, as a link's id is (`\ref(intro)`, `\link(intro)`).
Ids are Symbols on headings and figures, unique in one document-wide namespace.
An id is an authored identity: it is not an offset, page or occurrence, so it survives
unrelated edits. A duplicate id or missing target never stops editing: the reference
shows `[missing: name]`, Problems locates it, and preflight, export and `litryn compile`
(exit 7) refuse. A target on a [non-printing layer](AUTHORING.md#non-printing-layers) is refused the
same way, at the reference (problem 2003): output has nothing there to lead to. Generated Content
takes part with [the same rules](#generated-structure).

## Generated structure

A declared command's implementation can build the same [structure](CONTENT_VALUES.md#generated-native-vocabulary):
a heading with `id` and `numbered`, a list, a link, a reference, a figure with its caption. Ids
share the one document-wide namespace, so calls repeated with one id are a duplicate, reported
at the second call; a library's generated ids are qualified, `\ref(house.fig)`. Numbers count
through authored and generated entries together, in the order output actually has: an input a
callback omitted counts nowhere, and an input it moved counts where it landed. An authored input
forwarded twice counts once. All of this comes from what reached calls produced. Before trust the source
is the only evidence: the outline holds what is authored and a target only a call could generate
is not yet missing, so missing references are decided after trust. Structure grants no edit authority
([CONTENT_VALUES](CONTENT_VALUES.md#generated-native-vocabulary)). A generated entry's only source is
its call, where Reveal goes, and Rename id does not apply to it.

## Numbering, logical order and the outline

Every numbered thing takes the counter options of LANGUAGE_12 §8. `numbering:` is a style,
`arabic`, `roman`, `upper-roman`, `alpha`, `upper-alpha`, `symbols` or `none` (the counter is
off), or a format string, the label itself: `{n}` is this counter (`{n:i}`, `{n:I}`, `{n:a}`,
`{n:A}`, `{n:*}` in another style), `{1}` to `{6}` the current heading numbers, each in its own
level's style, and `{p}` a list item's parent label: `"Chapter {n}"`, `"Appendix {n:A}"`,
`"Fig. {1}.{n}"`, `"{p}{n}."`. It is written on the element, or in a style the element names
(`style:`, through `base`), or in a `for:` style of its kind (`\style(for: \heading(level: 1),
numbering: "Chapter {n}")`, `for: \figure`, `for: \list(kind: numbered)`; one of the exact level
wins over one of any level); `start: n` on a heading or figure, never in a style, sets the counter
there. Headings are unnumbered unless a numbering says otherwise; a numbered heading's default
label is the numbers of its level and those above it joined by dots (`1.2`), and its counter
restarts at any heading of a higher level. Figures are numbered by default, `Figure {n}`, and
restart at level-k headings when their `for:` style's format reads `{k}`. Numbered list items
default to `{n}.`. The label prefixes a heading, a caption takes it with a full stop (`Figure
3.`), `\ref` and the outline show it. Misuse is located: a heading, figure or list's own value
in typography, a style's as problem 3057. In the Outline, a selected heading or figure offers
**Numbering of level N headings** or **of figures**, which writes `numbering:` into that `for:`
style, or declares one, in one Undo step. `reset-at:` in a counter's style says where it restarts
by itself: `\heading(level: k)` at every heading of level k or a lower one, `none` never
(`\style(for: \heading(level: 2), reset-at: none)` numbers sections on across chapters); without
one a heading restarts at any heading of a higher level, and a figure, table, equation or note
at the headings its format reads. `reset-at: page` and any other value are problem 3171. Each
figure kind counts apart (`\figure(kind: plate)`, the kind a name, `figure` the default): its
default label is `Figure {n}`, `Listing {n}`, or the kind's name capitalised (`Plate {n}`), and
`for: \figure(kind: plate)` (specificity 1) beats `for: \figure`, which every kind takes. A list
of figures is `\contents(\figure)` or `\contents(\figure(kind: plate))`, each numbered figure
of that kind with its caption and, with `page-numbers: true`, its page; Outline → **List of
figures** writes one on an empty line, and **List numbering** writes `numbering:` into the
`\list` whose header holds the Source caret, one Undo step. Pending: `number-style`, `{tab}`,
`reset-at: page` (a note's number would depend on the page it is set on), raised note marks
(they would change every document with notes; for the maintainer's rebaseline), a counter label
that cannot be written shown as no label rather than a located problem, and the numbering of
lists a command builds (Q24). Counters
follow logical order, never paint order or coordinates: page order, a paginate's text at its
first page and a story at its first frame (frames on one page in source order), with the
stories named by `\document(reading-order: [cover, article, colophon])` moved to the front. A
story placed nowhere is not read and takes no numbers. A single name is written `[cover]`. A missing or repeated name is refused. The index is built from
source with the publishing graph, in time proportional to authored nodes, and never reads
layout.

`\contents(\heading, depth: 3)` stands alone on its lines and generates one read-only paragraph
per reading-order heading of level 1 through `depth` (a whole number 1–6, default 6), in logical
order, using the number and title from the index; `\heading(contents: false)` leaves a heading
out. Its subject says what it lists and defaults to headings, so `\contents` alone lists them
all. `\contents(\table)` lists the reading-order tables instead, each by its number and caption
("Table 2 Boats at the quay.", or "Table 2" with no caption); `depth:` is refused there, since
tables have no levels. `\contents(\figure)` is refused until figures are listed. It takes
`for: \contents` styles and its own `style:`; there is no per-entry `entry-style` yet. It is
resolved before layout and
takes no caret; its text is copied, never reparsed. With `page-numbers: true` each entry is
followed by a tab and the page its heading's (or table's) first line was set on, a table's
first line being its caption's when written above its rows, settled like a page reference
(see "Page references"); unless a style sets `tab-stops`, the entries' one stop is `(at: end,
align: end)`, so the numbers end at the right, and a `for: \contents` style with
`tab-stops: [(at: end, align: end, leader: ". ")]` puts a dotted leader before them. Pending: the
per-level `entry-style` ([ROADMAP](ROADMAP.md) F6).

`\page-number` and `\page-count` are the page-dependent fields, with running heads: generated
text naming the label of a decoration's page, and of the last page, its numbering's prefix and
style included ([page numbering](AUTHORING.md)). In repeated text they read the page the text is
painted on. In a text owner's own text (a paginate's, a story's or a frame's) they settle like page
references: `\page-number` is the label of the page its own line was set on and `\page-count` the
last page's, and the publication composes until each reads what it was set with (see "Page
references"). Running heads stay refused, located, in a text owner's own text.

The Outline panel reads the same index, without layout, and adds what calls generated once the
current revision has been composed under trust: it reveals a heading's or
figure's real source and never inverts generated text. **Rename id** is one checked
transaction over the declaration and every `\ref` and `\link` in the authored tree,
furniture included: exactly those Symbol bytes change, as one Undo step. It refuses a missing
or duplicated declaration, an invalid name, and a name already declared or referenced (a
dangling reference would silently bind). A reference spelled inside Lua text is not authored
vocabulary and does not change.

## Notes

`\endnote{…}` writes a note where its reference belongs: the note's mark stands there in the
text, and `\endnotes`, standing alone on its lines like `\contents`, sets the endnotes of its own
text written before it (after the previous `\endnotes`, if any) in that order, each after its
label hanging in an item's step (0.25in unless a style sets `start-indent`). The mark is the
note's label, generated and read-only like a `\ref`'s text, set in the surrounding text's style
with the `mark-style:` style over it; it is not raised (a mark is not a prose script).
A note's body holds paragraphs and, as an item's does, lists, figures and `\verbatim`, but no
heading or note; it takes `for: \endnote` styles and its own `style:`, never the formatting
around its mark, and its text is edited where `\endnotes` sets it, each edit writing the bytes
inside the note. In PDF the collected notes are a list of items, each labelled with its number.
Options: `style:`, `numbering:`, `start:` (a whole number from 1, element-only) and
`mark-style:` (a declared style's name). Footnotes and endnotes count apart, in reading order
through the document's texts, `"{n}"` by default; `numbering:` comes from the note, its `style:`
chain or a `for: \footnote` or `for: \endnote` style (`symbols` gives *, †, ‡, §, ‖, ¶, then
doubled), and the count restarts at `start:` and, as figures do, at the headings a format reads
with `{k}`. `mark-style:` comes from the note, its style chain or its `for:` style. An endnote that
no `\endnotes` after it in its own text collects is problem 2004, located at the note, and blocks
output.

`\footnote{…}` sets its note at the foot of the column holding its mark, after its label as an
endnote is, in that column's footnote area: the `for: \footnote` style's `space-before` (of the
first paragraph of a note that is no label) above the area, and the notes in it in their marks'
order, each paragraph with no space before or after it and no keeps. The area is one paragraph
box per column whose `stroke`, `box-width`, `fill` and `inset` come from the `for: \footnote`
style: `stroke: (top: …)` with `box-width: 30mm` is the usual short rule over the notes, drawn
over every column's area, a carried note's too, and `inset: (top: …)` places it that far above
the first note within the space before. Notes are set at the measure of the thread's narrowest
column in every column. The text gives way to them: a line holding marks is placed only where it,
every line of all its notes but the last, and the last note's first line fit above the column's
foot together with what the area already holds; the last note's further lines follow while they
fit and the rest is carried to the foot of the next column, placed there before that column's own
notes, so a note's first line always stands in its mark's column. A line holding a mark moves on
while a carried note is unfinished. A note carried past a paginate's last page adds pages of note
lines; carried past a story's last frame it is overset, and a story whose text is overset sets no
note. A note is never on the baseline grid. A paragraph whose keeps, with its notes' first lines,
fit no fresh column top is refused in a paginate (problem 3091, LIVE_PUBLISHING). A footnote's text is edited where it is set, as an endnote's is. A footnote stands in text
set in a story's or paginate's frames; in a frame's own text it is set at that frame's foot, in a
page's repeated text it is refused. A table's row places the notes its cells reference as a line
does its own, below it in the area of the column holding the row, and a row they do not fit beside
moves on with its row's rules; a cell spanning rows places its notes with those rows' as one, when
the last row it spans is set; a table that spans the frame's columns is a span band, its notes
carried under it as a spanning paragraph's are; a repeated header row shows its marks again, its
notes once. A split
paragraph's lines in a column are one part: the notes they reference stand in that column's area,
and a part is as many lines as fit above them. A span band holds no area: a spanning paragraph's
notes are carried to the foot of the first column under its band (placed first there), and a band
of columns that a span closes holds its notes at its own foot, its height (balanced or not)
holding them. A note's text has no drop cap, break, table, lanes or span (problem 3090, located at
the first mark). An empty note, `\endnote{}` or `\footnote{}`, holds one caret line between its
braces where its text is set, as an empty `\item{}` or cell does, and is typed into there; that
caret line shares its line with the marker or label before it and is as deep as that line (its
leading or its glyphs' font, whichever reaches further), so an empty item or note fits, is overset
or is refused wherever the same body holding text would be. Pending:
`reset-at`, raised marks, endnotes collected from another text, and deletion in a paragraph
holding a mark, which, as in one holding a `\ref`, takes typing but no deletion in Document.

## Figures

```litryn
\figure(fig-river){
\group(width: 3in, height: 2in, fit: contain, alt: "The river"){\image("images/river.png")}
\caption{The river at dusk.}
}
\figure(fig-mark){
\caption{The mark, masked.}
\group(width: 3in, height: 1.5in, alt: "A green wash"){\masked-mark}
}
```

A figure is a story-owned block that follows its place in the text: inserting text before it
moves it, with its caption and across pages, while an `\image` in a page tree body stays on its
page. The inspector states which one a selected object is ([AUTHORING](AUTHORING.md#figures-and-placed-images)).
The figure's own options are the id (the subject, `\figure(river)`), `numbering:`, `start:`,
`anchor:` (`above`, the default, `top`, `bottom`, `outside` or `inside`, [Anchored objects](#anchored-objects)),
`align:` and `span:`, all optional.

Its body holds its picture and at most one `\caption`, separated by line breaks and comments on lines of their own. The
picture is a group whose box is the figure's: `\group(width:, height:, alt:, fit:, content-align:,
clip: bounds){\image("file", sha256:)}`, holding an [image file](#image-files) at its natural size
that the group fits as any group fits its children (`fit: contain | cover | stretch`,
`content-align` one of nine positions with a fit, `clip: bounds` the box), or
`\group(width:, height:, alt:){\name}`, holding one use of a named [`\artwork`](AUTHORING.md#masks)
written as its bare name. The picture may also be written directly: a bare
`\image("file", alt:, sha256:)` is its file's natural size, or scaled in proportion by the one of
`width` or `height` it writes (both refuse at the second; hold it in a group with a `fit` to fill a
box), and a use of an artwork, `\name(alt: "…")` (or a library's `\house.name`), is its natural
size and takes `alt` alone (a size, or any other option, is unknown there: hold it in a group to
give it a box). A use written anywhere else in text stands in its line (see "Anchored objects"),
and an unknown name in a figure is an unknown command, as anywhere. `width:` and `height:` (exact positive absolute lengths) are the figure's
size: both, or neither for its picture's natural size, which a fit, `content-align` and `clip`
need (one alone refuses at it). An image's natural size is its file's (its pixels at their stored
resolution, [image files](#image-files)), read again whenever other bytes are supplied under its
path; an artwork's is the far corner, from its origin, of what it draws at its inputs' own values,
exactly, so what it draws left of or above its origin overhangs the box as a sized one's does,
and one drawing nothing right of and below its origin has none and refuses at the picture.
`alt:`, the image's fit and an image's `sha256:` are optional, and these are the picture's only
options. PDF output gives
`alt:` to readers; `alt: ""` says the figure is decoration ([tagged profile](LIVE_PUBLISHING.md#tagged-pdf-profile)).
A `\group`, `\image` or artwork use in a figure's body is the figure's picture, never a page-tree
object.
A body with no picture refuses at the figure; a second picture or caption, text or any other
command refuses where it stands, as does anything in the group but one bare artwork use. Spaces,
tabs and line breaks between its parts are layout whitespace, as between a list's items or a
table's rows (LANGUAGE_12 §12, "Paragraphs": where a source line breaks never matters), so
`\figure{\group(…){\buoy} \caption{…}}` may stand on one line; any other text between them
refuses.

The caption is laid out above the picture when it is written before it and below when written
after, and tagged PDF reads it there too, before or after the picture; either way it is kept with
the picture and takes `for: \caption` styles, and the generated
`Figure N.` prefix is read-only. The figure itself is not a caret position; deleting its source
deletes exactly it and leaves the surrounding text. A figure too tall for any region is overset,
visibly.

### Anchored objects

```litryn
A red can \group(width: 3mm, height: 3mm, alt: "Red can"){\can} marks the port side.

\group(width: 1.6in, height: 0.7in, alt: "The slipway mark", anchor: bottom, align: end){\buoy}
```

A `\group` holding what a figure's picture holds (one `\image` or one artwork use), with both its
`width` and `height` or neither (its picture's natural size, as in a figure), or a bare `\image`,
written in a story's text, is anchored there (LANGUAGE_12 §5). A bare `\image` is its file's
natural size, or scaled in proportion by the one of `width` or `height` it writes; both refuse at
the image (hold it in a `\group(width:, height:, fit:)` to fill a box), and it takes `alt`,
`sha256`, `anchor`, `align` and `span` as a group does. With no `anchor:` or `anchor: inline` it
stands in its line like a large letter: its width is its advance, never stretched, tracked or
scaled, its bottom stands on the baseline, and its line grows to hold its height (one shorter than
the text changes nothing). Lines may break before and after it (UAX #14's rule for U+FFFC, which
stands for it in the text: the text layer and copied text read that character). It is one caret
cell: the caret stands before and after it, Backspace after it or Delete before it removes its
whole command (with a space beside it where two would meet), a selection holding it deletes it,
and typing beside it types into the text there; copying a selection holding one is
refused (it is no text), and Source copies its command. `anchor: above` sets it on lines of its own, as a
figure, with `align: start | center | end` in its column. An object in its line is refused in a
heading, caption, note or a table's header or footer row (which repeat as text alone), and with
`align:`; in a body row's cell it stands in its line as in a paragraph, turned with the cell's
text in a turned cell.
An anchored group takes only these options (`width`, `height`, `alt`, `fit`, `content-align`,
`clip`, `anchor`, `align`, `span`; a fit, `content-align` and `clip` with its box): a group's transform, opacity, `blend`, `shadow` and `glow`
([AUTHORING](AUTHORING.md#processing-order)) are a page group's, and written here they are an
unknown option, located at it. Its `alt` is for readers of the PDF: one on its own lines, at the
top or bottom or in a margin, with alternative text that is not empty, is a `Figure` with it, and
one without is decoration ([tagged profile](LIVE_PUBLISHING.md#tagged-pdf-profile)); one in its
line is its paragraph's content (its `alt` is not read yet).

`anchor: top` and `anchor: bottom`, on a figure or such a group written on lines of its own, set
it at the top or foot of the column where its anchor falls: the line written after it. It is
composed where it is written and keeps with that line, so a column holds the two together or the
two go on to the next column, which then stands short (there are no floats); once the column is
filled, its objects at the top stack there in order, those at the bottom at its foot, each its
space-after apart from what follows it, with a figure's caption kept whole beside its picture, and
the column's other lines move past them in their order. Its own space-before is dropped; a break
before its anchor line is taken before the object. One taller than a column is overset. Not yet:
an object at the top or bottom in text with footnotes, a table's header or footer rows, split or
spanning paragraphs or the baseline grid, or in columns that balance (problem 3096, at the
object); one written in a list, note, table, heading, caption or paragraph box (refused at its `anchor`); a table
at the top or bottom.

`anchor: outside` and `anchor: inside`, on a figure with no caption or such a group on lines of
its own, make it a margin note: it stands in the page margin away from the binding (`outside`)
or towards it (`inside`), one `gutter` of its frame (4mm when the frame writes none) from the
frame's columns, its top at its anchor line's top (the first line of the paragraph written after
it). Without a `binding` pages have no sides, and outside is the right margin, inside the left.
It takes no room in its column and moves no text (text yields to it only through wrap, which an
anchored object does not take yet). Notes in one margin of a page stack in order, each a gutter below the one before
when they would meet. Refused at the note (problem 3107): one that would leave its page across,
or reach below the page's bottom margin, and one written last in its text, which has no anchor
line. A margin note's figure takes no caption and no `align` (refused where written), and one in
a list, note, table, heading, caption or paragraph box is refused at its `anchor`.

`span: all` (or a number of columns from 2 to 16) sets a figure, with its caption, or such a group
on its own lines across that many columns of its frame from the first, as a paragraph's or a
table's `span` does: the text before it is set in the columns above it and the text after it in
the columns below, and `align` places it within the width it spans. In a frame of one column it
is its column. A span on an object in its line or on a margin note is refused where written, as
is one out of range. Each refused value is refused where written. A shape written in text is
refused at it: draw it in an `\artwork` and write the artwork's use. An artwork's use written
directly in text, `\cone(alt: "…")`, stands in its line at its natural size, as a `\group` with no
box holding it does, and takes `alt`; `\cone{}` with an empty body ends its name where text
follows. Another `anchor` on it is refused at the use (lowering sets an object on its own lines
before any declaration is known: hold it in a `\group` for that), as is a size or an input. Not
yet: `x`/`y` and wrap options on an object in text (each refused where written), and an inline
object's `alt` in tagged PDF.

## Text wrap

```litryn
\page(harbour, size: a5){
  \frame(text, x: 18mm, y: 18mm, width: 112mm, height: 174mm, columns: 2, gutter: 6mm)
  \rectangle(x: 60mm, y: 40mm, width: 35mm, height: 30mm, fill: sand, wrap: bounds,
             wrap-gap: 3mm)
}
```

A `\rectangle`, `\ellipse`, `\line`, `\path`, drawn outline (a declared one, `\lens(x:, y:)`),
`\image`, `\group` or use of an artwork (`\bollard(x:, y:)`) on a page, directly in its body or
in groups, takes `wrap: none |
bounds | outline | jump | jump-column` (`none` by default), `wrap-gap` (Insets: one length or a record of
`top`, `right`, `bottom`, `left`, none below zero) and `wrap-side: largest | left | right |
both` (`towards-spine` and `away-from-spine` with a `binding`, by the page's side); the last two
go with `wrap`. The text of every frame on its page whose columns its box meets goes around it,
whatever the paint order, unless the frame has `wrap-ignore: true`, stands inside the wrapping
group itself or is the wrapping use's own text. Its wrap is its box (x, y and its size, an image's natural or written one; a line's
from its start to its end; a path's or a drawn outline's end points and its curves' extremes from its x and
y), through every transform of the groups it stands in, upright; a group's is the box around what
its children show (each child's box, a frame's included, kept within the clips between it and the
group, the group's own clip included), and a use's the box around what its artwork shows there,
its inputs applied, upright
on the page, a stroke beyond the box not counted, grown by its gap; a line along an axis with no
gap blocks nothing. Under a group that clips, it is the part that shows: its box kept within the
bounds of each clip above it, the clip taken in its group's coordinates (outside the group's
`fit`, as it is painted) through the group's transforms, upright, so under a turned clip a little
more than shows; one its clips hide entirely wraps nothing. A mask does not narrow it: a masked
object wraps its whole box. Across that band `bounds` keeps the text on one side: `left`
left of it, `right` right of it, `largest` (the default) the wider side, left on a tie; `both`
on both sides; `jump` keeps every line off it, the text going on below it; `jump-column` ends its
column at its top. A line meets a wrap when its own height from its top overlaps the wrap's:
what the wraps meeting it leave of its column are its stretches, those at least a quarter of the
column's width, left to right; a stretch narrower is no room. With none the line goes down past
the wraps meeting it (or to the next column past a `jump-column` one). With one the line is set
in it, at its width less the line's indents. With more (text on both sides) the line is set in
the first, opening a row: the paragraph's next lines take the row's next stretches in turn, each
at the row's baseline, as long as it is no taller above or below its baseline than the line that
opened the row; then the text goes on below the row. A row ends with its paragraph. Wraps add up.
A shape moved moves the text around it, and only the stories on its page are composed again. A
caret moved up or down passes a row's other stretches to the row above or below; moved left or
right it runs from one stretch into the next.

```litryn
\artwork(tide){\rectangle(x: 112mm, y: 26mm, width: 18mm, height: 40mm, fill: sand)}
\paginate(notes, size: a5, margin: 18mm,
          decorations: (first: [compass], rest: [\tide(wrap: bounds, wrap-gap: 3mm)])){…}
```

Inside an artwork the same objects take a wrap too (the compass's needle, `\rectangle(…, wrap:
bounds)` in its artwork): it wraps on every page a use or a decoration places the artwork,
what it shows there through the use (its inputs applied) and within the clips above it in the
artwork and on the page, reaching every frame on that page, the artwork's own text frames
included, except one inside a wrapping group of the artwork itself; a nested use's wrap is its
artwork's shown box through both uses. An artwork used only as a mask is placed nowhere and wraps
nothing. A decoration written as a call takes the wrap options too, `[\tide(wrap: bounds)]`: the
box around what its artwork shows, on every page its `decorations:` key gives it (a paginate's
first page, its later ones, a side's), generated pages included, never its own text.

```litryn
\path(x: 77mm, y: 103mm, fill: weed, wrap: outline, wrap-gap: 1.5mm){\to(x: 0mm, y: 16mm)
  \to(x: 18mm, y: 16mm) \close}
```

`wrap: outline` follows the object's own outline instead of its box: a `\rectangle` (its corners
too), `\ellipse`, `\path`, drawn outline or boolean shape, or a `\group` of such shapes (their
outlines together), in a page's tree, takes it. Its outline is its geometry flattened as the
boolean operations flatten it (chords within 1/4096in on the 1/65536in grid, non-zero), its path
and not its stroke, through every transform of the groups it stands in, exactly; a line meets it
where the outline, grown by its top and bottom gap, crosses the line's band, and it blocks the
outline's extent across that band (each edge's ends at the band's top and bottom, rounded
outward) grown by its left and right gap, out to the column's edge on the side it keeps the text
from. `wrap-side` chooses that side as for `bounds` (`largest` once for the object, by its whole
extent in the column); `both` blocks only that extent. A line with no stretch at least a quarter
of its column steps down the 1/64in lattice from the column's top, as in a shaped frame, so lines
beside an outline lengthen as it narrows (the breakwater in `examples/text-wrap.litryn`). Each
column of a frame reads only the outlines reaching it.

An image's outline is its picture's rectangle, or for a PNG with transparency (an alpha channel
or `tRNS`) the pixels that show: each pixel row of the picture as shown (orientation applied)
from its first pixel with alpha above zero to one past its last, holes inside a row not counted,
one ring for each run of rows showing any, its edges on the pixel grid mapped onto the image's
placed box (left and top rounded down, right and bottom up, so no visible pixel lies outside it)
and through its placement (the star in `examples/text-wrap.litryn`). The outline is traced once,
when the host decodes the file, and kept with the file in the project's bank; layout reads it,
never pixels. A group's outline takes its images' with its shapes'.

Not yet (refused where written): a wrap geometry (3121); `wrap: outline` on a PDF's or SVG's
drawing, a line, a use of an artwork or a decoration, on anything under a
clip or a mask or with one inside it, and inside an artwork (3158); a wrap option
written wrongly or without `wrap` (3119); a wrap on an object written in text (an anchored
`\group`, `\figure` or `\table`, whose place follows layout), refused at its wrap's value;
text beside a wrap with a table, split or spanning paragraphs or the baseline grid, refused at
that text (3122); and beside a wrap each with its own problem: a list, at its first item's text
(3161), a drop cap (3162) and a first line's style (3163), each at its paragraph, and columns
that balance, at the story's first paragraph (3164). In a shaped frame or on a path these four
stay 3122.

Footnotes beside a wrap are set as anywhere else: a column's note area stands at its foot across
the notes' measure and takes no wrap, the text above it keeping to its wrapped stretches. A wrap
reaching below the top of a column's note area (its gap included) is refused at the text of that
area's first note line (3159): move the object up clear of the notes. In a shaped frame or on a
path footnotes are refused at the first mark (3122).

An object at a column's top or bottom (`anchor: top | bottom`) beside a wrap moves its column's
lines as anywhere else, but those lines were set at the stretches where they were written: a move
is taken only when no wrap meets a moved line where it was set nor where it moves to, the object's
own lines included. Any other move is refused at the object (3160): write the object elsewhere,
or move the wrap to another column.

## Shaped frames

```litryn
\let(bay: \path{\to(x: 112mm, y: 0mm) \to(x: 112mm, y: 70mm, via: (x: 100mm, y: 40mm))
  \to(x: 0mm, y: 70mm) \to(x: 0mm, y: 0mm, via: (x: 12mm, y: 40mm)) \close})
\page(harbour, size: a5){
  \frame(pond, x: 18mm, y: 18mm, shape: \ellipse(width: 112mm, height: 90mm), inset: 3mm){…}
  \frame(quay, x: 18mm, y: 116mm, shape: bay, columns: 2, gutter: 5mm){…}
}
```

A frame in a page's tree (directly in its body or in its groups) or in an artwork takes `shape:`
in place of `width` and `height`: a
geometry call (`\rectangle`, `\ellipse`, `\path`, `\union`, `\intersect`, `\subtract`) or a
declared outline's name, as `clip:` takes one. `x` and `y` place the outline's own origin; the
frame's box is the outline's bounds from there (its end points and its curves' extremes), and
its width and height are theirs. Its text flows inside the outline, flattened as the boolean
operations flatten (chords within 1/4096in on the 1/65536in grid, nonzero fill). `columns` and
`gutter` cut the box as a rectangle's; each column's lines take the outline's room in that column.
`inset` is the distance every line keeps from the outline. A line's stretches are what is inside
the outline across its whole height, less the inset at each end, those at least a quarter of the
column's width; a text wrap on the page cuts them further. Where a notch leaves two, the text runs
on both sides of it, as beside a wrap with `wrap-side: both` (Text wrap): each line from the left
stretch into the right one. With none, the line goes down to the next sixty-fourth of an inch
below its top, counted from the column's top, or to the next column past its end. `fill` and `stroke` paint the outline itself. Typing, moving the
frame or changing its shape recomposes its text as for any frame.

In a group the frame's outline, its columns and its room stay in the frame's own coordinates, so
its lines are those of the same frame on the page; the group's transform (move, turn, scale)
applies once, to its paint, its carets and its clicks, as for a rectangular frame in a group. A
page's wraps reach it mapped into those coordinates. In an artwork each use's instance frame takes
the artwork's outline, resolved once, in the artwork's coordinates; an artwork's frame has no
`inset`, `columns` or `gutter`, shaped or not.

Refused where written (problem 3134): `width`, `height`, `area`, `corner` (a rounded outline is
the shape's own, `\rectangle(corner:)`), `column-balance` or a stroke by edge with `shape`, a shape
that is no geometry, and an empty one; in an artwork, an artwork input read in the shape (problem
3050: an artwork's outline is the same in every use). Text in a
shaped frame is plain paragraphs: footnotes, tables, lists, split or spanning paragraphs, the
baseline grid, drop caps, first-line styles and objects at a column's top or bottom are refused at
that text (problem 3122).

## Frame alignment

```litryn
\frame(card, x: 18mm, y: 18mm, width: 112mm, height: 40mm, inset: 4mm, vertical-align: center){…}
```

A rectangular frame's `vertical-align` places its composed text in its box: `top` (the default),
`center`, `bottom` or `justify`. It moves lines that composition has already set and placed:
what each column holds is what it holds at the top, so a frame holds as many lines aligned as it
does at the top, and a thread runs on from it at the same place. `center` and `bottom` move all
the lines of all the frame's columns down by one amount, the least room any of its columns
holding lines leaves (from the lowest end of its lines, the last line's depth below its baseline,
to the foot of its box less the inset and above its footnotes), half of it rounded down to the
layout unit or all of it, so its columns keep one top. `justify` spreads each column's own room
between its lines: a line starting at or below the end of the line before it begins a step (a
list's marker shares its item's line), and step k of n moves down that room times k over n − 1,
rounded down, so the column's last line ends at its foot and its first stays at its top; a
column of one line stays at the top. Every frame of a thread aligns its own lines, a full one by
the little it leaves; a paginate's generated frames are aligned to the top.

Refused at the value (problem 3165): a word other than these four; other than `top` with
`shape:` (a shape's room changes with height, so its lines would need composing again); and other
than `top` where a frame's lines cannot move without leaving what set them: a text wrap reaching
one of its columns (`wrap-ignore: true` lets it align), a line on the baseline grid, an object at a
column's top or bottom or a spanning paragraph's line in it, and for `justify` also a table's, a
split paragraph's or a drop cap's line (they stand side by side or by a pitch). With `along:` it is
an area option, refused there (problem 3135).

A frame's `first-baseline` says where each of its columns' first lines stands: `ascent` (the
default), `cap-height`, `x-height`, `leading` or a length of zero or more. The first line's
baseline stands that far below the column's top (the top inset): `ascent` is the line's own height
above its baseline (the larger of its leading's part above the baseline and its faces' ascent),
which is where a first line always stood; `cap-height` and `x-height` are the cap height and
x-height of the face its paragraph starts with, at that size (0.7 and 0.5 of the size where the
face gives none); `leading` is its paragraph's leading; a length is itself. Its ink may then rise
above the top inset. It applies to the line standing at a column's top (in a frame's column, or
a band at its frame's top; not one below a spanning paragraph, nor after a paragraph box's top
inset or a page break's kept space), not to a table's, a split paragraph's or an object's lines,
and it is composition: a column whose first line stands higher holds more lines, and the thread
runs on from there. On the baseline grid the first line then goes down to its grid line. Refused
at the value (problem 3166): a word other than these and a negative length; other than `ascent`
with `shape:`, in a story a wrap reaches (their searches take a line's height as independent of
where it stands) and in text with an object at a column's top or bottom. With `along:` it is an
area option (problem 3135).

## Auto-size frames

```litryn
\frame(note, x: 18mm, y: 204mm, width: 112mm, inset: 2mm, grow: up){A frame as tall as its text.}
```

A rectangular frame that writes no `height` is as tall as its text, derived each time it composes
and never written into source. `grow: down` (the default) keeps `y` as its top edge; `grow: up`
keeps `y` as its bottom edge, the frame's top then standing above it. Its text area is composed in
a column with no foot first, then the frame is set to hold exactly what its text reaches: its
lowest line's end below the column top, with the room its footnotes take, plus its insets. An empty
one is its insets tall. Such a frame never oversets, and a page or its bleed does not bound it: one
grown past its page's bleed is a warning (4006), since output trims it away. It is the frame holding
its own text, or the last of its story's `through:` list (the one its text ends in), and
`vertical-align`, `first-baseline`, the baseline grid, footnotes and every text it can hold work as
in any frame (an aligned grown frame has no room left to move its lines). The editor's frame
inspector shows its Height read-only; a canvas resize changes its width alone; **Fit frame to
text** leaves it unchanged.

Refused (problem 3176): `grow` with `shape:`, `along:` or `area:` or with `height` written, a word
other than `down` and `up`, at the option; an omitted height on a frame its story runs on from, at
the frame; in an artwork (its frames compose afresh for each use) `grow` and an omitted width or
height; an omitted `width` (a width fitted to the longest line is not built), more than one
column and `column-balance` (columns that grow are not built), at the frame or the option; a text
wrap reaching its column (a wrap's place does not move with the frame; `wrap-ignore: true` lets it
pass) and an object anchored at its column's bottom, at its `grow` or else the frame. A wrap below
where the frame ends reaches nothing.

## Text on a path

```litryn
\let(arc: \path{\move(x: 0mm, y: 40mm) \to(x: 112mm, y: 40mm, via: (x: 56mm, y: 0mm))})
\page(harbour, size: a5){
  \frame(arch, x: 18mm, y: 22mm, along: arc){Welcome to the old harbour}
  \frame(under, x: 18mm, y: 22mm, along: arc, path-side: bottom, path-end: 110mm){high water}
}
```

A frame in a page's tree, in its groups too, or in an artwork takes `along:` in place of `width`
and `height`: a
geometry call or a declared outline's name, as `shape:` takes one, holding one subpath, open or
closed (a closed one's text starts at its first point). `x` and `y` place the path's own origin;
the frame's box is the path's bounds. The path is flattened as the boolean operations flatten it
(chords within 1/4096in on the 1/65536in grid), each chord's length exact to 2^-32in. Its text is
set in one line, as long as the path between `path-start` and `path-end` (lengths along the path
from its start; zero and its whole length by default). Each letter (each cluster) stands on the
path at the middle of its advance, turned to the path there; the letters keep their places on the
line from that middle and its anchor line, through the axes its `path-effect` gives it at its
place, with t the unit direction of the path there (reversed on `path-side: bottom`), n = (-ty,
tx) and s the sign of tx (1 where tx is zero): `rainbow` (the default) turns the letter to the
path, axes (t, n); `skew` keeps its verticals vertical, (t, (0, s)); `ribbon` keeps its
horizontals horizontal, ((s, 0), n); `stair` keeps it upright, only placed; `gravity` turns it so
that its vertical points from its place at the middle of the path's extent as flattened (its
chords' ends, not its control points: a symmetric arc's control box is centred on its apex):
with g that unit vector, taken on the side of n (rainbow at the middle itself), its axes are
((gy, -gx), g). Each unit vector is an exact ratio over a floor root, truncated toward zero. Where the path runs straight up or
down, skew and ribbon flatten a letter to a line, which takes no click. `path-align` names the anchor line, the line of the text that stands on the path:
`baseline` (the default), `ascender` (the line's largest face ascender at size above the
baseline: the text hangs from the path), `descender` (its largest face descender below the
baseline: the text stands on the path clear of its descenders) or `center`, midway between those
two (truncated toward zero to 2^-32in); an inline object's height is not a face's. `path-side:
top` (the default) reads the path from its start; `bottom` reads it backwards from `path-end`, the
text on its other side. A frame on a path holds
one line: the next line goes to the next frame of its thread, a path's or any other, and what no
frame holds is overset. No paragraph spacing applies on a path and no wrap reaches it. `stroke`
draws the path itself. In a group, or in an artwork's use, its line is laid out along its path in
its own coordinates and the transform above it composes once, as for a shaped frame.

Its text is edited in place as any line's is: each caret stop stands at its letter's edge turned
with it, from the same placement that paints the letter, and a selection highlights each letter's
cell turned with it; a click on a letter places the caret at its nearer edge, Left and Right move
along the path, and typing, Backspace, Delete and a selection's deletion work as on a straight
line. An empty frame on a path takes no caret. A turned table cell's text takes its caret the same
way. In the frame inspector, Shape sets a frame Along a declared outline, Path side sets Top or
Bottom, Path align its anchor line and Path effect how its letters stand, each one Undo step; the
default removes the option. Shape set to a rectangle, an ellipse or a declared outline takes a
frame off its path: its box or shape is written in place of `along:` and every path option written
on it is removed, in the same Undo step. The caret, a selection's highlight and a click follow each effect's
axes as they follow rainbow's.

Refused where written (problem 3135): `width`, `height`, `inset`, `gutter`, `columns`, `area`,
`corner`, `column-balance`, `vertical-align`, `first-baseline` or `shape` with `along`, a path option without `along`, an `along`
that is no geometry, empty or of two subpaths, a `path-start` or `path-end` past the path or out
of order, a `path-side`, `path-align` or `path-effect` word not listed above, and in an artwork an
artwork input read in the path. Text
on a path is plain paragraphs, as in a shaped frame (problem 3122), with no strike, underline,
overline, link or paragraph box either.

## Tables

```litryn
\let(ink: (r: 32, g: 40, b: 52), hairline: (paint: ink, width: 0.5pt))
\style(table-head, font-weight: 700, stroke: (top: ink, bottom: hairline))

\table(tides, column-widths: [16mm, 1fr, 1fr], header-rows: 1, header-style: table-head){
  \row{Time | Height | Note}
  \row{06:12 | 2.4 m | High water}
  \row(stroke: (bottom: ink)){\cell(span: 2){Calm all morning} | 0.3 m}
  \caption{Readings at the outer wall.}
}
```

A table is a block of its story's text, standing where a list or figure does (in the text
itself, also inside a paragraph, a `\block` or a list item); its body is code (comments may follow on
a line) holding `\row`s and at most one `\caption`, before the rows or after them. A row's body
is its cells separated by `|`: a cell is its text, or exactly one `\cell(…){…}` with only layout
spaces around it, whose body holds blocks (paragraphs, lists). Only a `|` written directly in a
row's body separates cells; in a `\cell`, in braces or anywhere else it is text, and `\|` writes
one in a row. A blank line in a bare cell is refused (a cell of paragraphs is a `\cell`). The
number of columns comes from the rows, each `\cell(span: n)` counting `n`; a row's cells stand, in
order, in the columns no cell of an earlier row spans into (`\cell(row-span: n)`), and rows whose
cells and the cells spanning into them make different counts are refused at the row, and so are
more than 64 columns.

The table's options: its id (the subject), `column-widths` (one per column: a length, a
percentage of the table's width, or `fr` parts of what the others leave; `1fr` each by default;
`fr` is a unit only here), `width` (a length or a percentage of the column; the column's measure
by default), `header-rows` and `footer-rows` (counts of rows, the first and the last; they repeat after every
break), `cell-inset` (every cell's inset, a length or an `(top:, right:,
bottom:, left:)` record; 2pt above and below and 4pt at the sides by default), `fill`, `stroke`
(the outer border, a line or edges) and `corner`, `row-rule` and `column-rule` (lines between rows
and between cells), `header-style` (the style of its header rows), `align` (`start`, `center`,
`end`: where a table narrower than its column stands), `alternate-fill` (a fill for every other
body row: the second, fourth and so on, counted from the first body row across every break, header
and footer rows never counted or filled, a row's own fill painted over it), `style`, and the
counter's `numbering:` and `start:`. A row takes `fill`, `stroke` (its edges, drawn across the table), `min-height` and
`style`; a `\cell` takes `span`, `row-span` (the rows it spans, its own first, within the table
and within its header, body or footer rows), `fill`, `stroke`, `corner`, `inset` (instead of the
table's `cell-inset`), `vertical-align` (`top`, `center`, `bottom`), `rotation` and `style`. A row's style, or for a
header row the table's `header-style`, gives its cells text and paragraph properties and the row
its box (`fill`, `stroke`); a table's `style` its cells' text and the table's box.
`\style(for: \table, …)` and `\style(for: \row, …)` style every table and every row as their own
`style:` would, after it (a header row's `header-style` stands as its own); `for: \cell` is not admitted yet (cells written bare, `a | b`, do not
read a style). Booktabs is a
header style with `stroke: (top: ink, bottom: hairline)` and `stroke: (bottom: ink)` on the last
row. `anchor` other than above is refused where written until its table slice lands (STATUS), as
is a table inside a table and a paragraph box inside a cell.

A cell's `rotation` is `0deg`, `90deg`, `180deg` or `270deg`, counter-clockwise as everywhere
(another angle is refused where written). Its lines are composed upright and then turned with
their block: half a turn about the block's centre, where an upright cell's block stands, upside
down; a quarter turn reads up the cell from its foot, its first line at the cell's left, and
three quarters down from its top, its first line at the right. A quarter-turned cell's measure
is the widest of its lines set unbroken (each from its start or a hard break to the next; over
all its paragraphs), so its lines break only where written, and the cell stands that measure and
its top and bottom insets deep: its row is at least that deep, as it is at least as deep as an
upright cell, and needs no `min-height`, which stays its least height. Its lines turned lie across
the cell and must fit there, and in a deeper row `vertical-align` places the cell as an upright
one, and spanning rows (`row-span`) it stands in them as an upright cell does, deepening the last
when its measure is longer than they are. A link in a turned cell turns with its text: its PDF
link box stands over its turned words. A strike, underline or overline in a turned cell (written,
or a named format's) is drawn turned with its letters, the same line an upright cell draws, turned
with the block, and a picture in its line (in a body row) turns with its text, its width and
height counted as an upright cell counts them. A list in a turned cell is refused at its item:
its marker hangs beside the item's first line, which turned text does not place yet. A quarter-turned cell
holding a footnote's mark, in a spanning table or in text with an object at a column's top or
bottom is refused at its text (problem 3155). Turned
text takes a caret where it stands, its caret and highlights turned with its glyphs as on a path
("Text on a path"), and typing writes into its cell; Edit → Turn table cell… writes a cell's
rotation.
Repeated header and footer rows repeat it turned; a tagged PDF reads it in its order.

Columns resolve against the story's column measure, its thread's narrowest column (columns of
one exact width may round a unit apart): the table's width, then each length, then each
percentage of the width (rounded once), then the `fr` columns share exactly what is left, each
one's edge the rest scaled by the parts up to it and rounded once. Without an `fr` column the
table is as wide as its columns. A table stands in a paginate's or frame's columns as in one; in a
column a unit wider than the narrowest it stands from the column's start the same, and its cells'
text has that unit more of measure, as a paragraph box's text has. A table wider
than its column, or in a thread whose frames' columns differ in exact width, is refused at its
first cell's text. Cells stand side by side from their row's
top; a cell's text is composed at its width less its insets, with the paragraph's own composer,
and its first paragraph's space before and last paragraph's space after give way to the cell's
insets. A row is as deep as its deepest cell, or its `min-height`; a `center` or `bottom` cell
moves down by half (rounded down) or all of what it leaves. A cell spanning rows stands from its
first row's top beside the rows it spans and is no part of their depths; the last row it spans is
at least as deep as it reaches, and it aligns within the rows it spans. Its fill and strokes cover
those rows, and a row rule stops at it. Its parts paint behind the text, the
table's fill, the rows' (each over its alternate fill), the cells', then the rules and the cells',
rows' and table's strokes.
Rows never split; a table breaks between rows across columns, frames and pages. A row that does
not fit where it falls moves to the next column, frame or page, with the rows after it; the table's
header rows keep with its first body row and its last body row with its footer rows, so every part
holds a body row, the rows a cell spans keep together and break as one row, and a caption keeps with the row beside it (before the rows, the first part;
after them, the last), never repeated. The header rows repeat at the top of every later part and
the footer rows at the foot of every earlier part, right below its last row: each part after a
break starts below the header rows' height, and once the table breaks every body row leaves the
footer rows' height free below it. The repetitions are generated: they paint as the rows written
in the first and last parts do (their text, boxes and strokes) and are never written to source;
they are read-only, so a click on one takes no caret and grants no edit, and editing the written
header or footer row changes every repetition. Header rows taller than
a column at whose top they stand, or header and footer rows leaving no room for a row in a column
the table continues in, are refused at the table's first row (problem 3089). A row taller than a
column is overset, and so is what follows it. Each part is drawn as a whole table: its fill,
outer stroke and corners close where it breaks, a row keeps its own strokes, and a row rule stands
only between a part's rows. Columns whose last text holds a table are not balanced (`column-balance`).
A cell's paragraphs are never split into lanes: a cell whose style, or what encloses the table,
sets `split` is refused at its paragraph (problem 3083).

A table is numbered by itself, `Table {n}` by default (its counter's `numbering:` and `start:`
as a figure's), its caption takes the label, `Table 1.`, read-only, and `\ref(tides)` writes it.
Cells are the story's text: typed into, deleted in and formatted (Strong, Emphasis, Strike, a
named format) in place, upright or turned, wherever the table is written (first in its text or on
its own lines after other text), as a list item's and a caption's text are; Enter and a typed
line break are written there as in an upright cell, and the empty line a break at a turned
cell's text end opens takes the caret, turned as the line before it. Backspace on the empty line
a break at a cell's text end opens, upright or turned, removes that break, as Backspace at a
line's start removes the break before it elsewhere. Up and Down step through them
in source order, and an edit across a `|`, a row or a table's braces refuses. Enter in a cell, at the
caret or over a selection in it, writes a line break, `\newline{}`, as one typed there: a bare cell
holds no blank line, and a cell's paragraphs are written in Source as `\cell{…}`. Deleting a bare
cell's last character writes the cell `\cell{}`, whose empty body keeps the caret, as emptying a
written cell writes `{}`; a bare cell holding no text has no caret (type into it in Source, or write
it `\cell{}`). Edit → Insert
table… writes a table of the given columns and rows on an empty Source line.

A Lua command builds a table with `doc.table`, `doc.row` and `doc.cell`, the options by name with
underscores, and a column's `fr` share as `doc.fr(n)` (LANGUAGE_12 §9a, task amendment 15):

```lua
doc.table{id = 'tides', column_widths = {16 * mm, doc.fr(1), doc.fr(1)}, header_rows = 1,
          header_style = 'table-head', body = {
    doc.row{body = {'Time', 'Height', 'Note'}},
    doc.row{stroke = {bottom = 'ink'}, body = {doc.cell{span = 2, body = 'Calm'}, '0.3 m'}},
    doc.caption{body = 'Readings at the outer wall.'}}}
```

A row's values are its cells, a `doc.cell` or a bare cell's text; a caption stands first or last in
the table's body. The table is the same table written in source: its numbers, references, tags,
breaks and refusals, located at the call ([CONTENT_VALUES](CONTENT_VALUES.md#generated-native-vocabulary)).
Its text is generated and read-only, except a cell body passed through `doc.forward`, which stays
the author's.

## Image files

`\image("images/river.png", x:, y:)` names its file: the subject, written first, is a String locating a
project image by the same rule as `\use`, ending in `.png`, `.jpg`, `.jpeg`, `.tif`, `.tiff`, `.pdf`
or `.svg` (a PNG, a JPEG, a TIFF, a PDF or an SVG, as its bytes must be). Nothing else needs writing: the digest of what is at that path is its identity
for this build, and replacing the file changes what paints. The image paints at its natural size,
its pixels at their stored resolution (a PNG's `pHYs` in pixels per metre; a JPEG's JFIF density
per inch or per centimetre, else its EXIF `XResolution` and `YResolution`, else its XMP
`tiff:XResolution` and `tiff:YResolution`, exactly; a TIFF's own `XResolution` and `YResolution`;
72 ppi without one or in another unit), read from the file's header when the graph locates it. An
EXIF orientation (a JPEG's, a PNG's `eXIf` or a TIFF's `Orientation`) is applied: the picture is shown turned or mirrored as it asks, in the preview and in
output alike, and for orientations 5 to 8, a quarter turn, its natural size is that of the picture
as shown, its width the stored height. One of `width:` or `height:` scales it in proportion; both refuse at the
second, since a box to fit an image to is its [group's](AUTHORING.md#images-file-natural-size-fitting-and-cropping)
`width`, `height`, `fit` and `content-align`, and a crop is that group's `clip: bounds`. An image
has no `fit`, `align`, `clip` or adjustment: a brighter or higher-contrast photo is a new file. A
file whose header does not read is refused at the image (problem 3064). A JPEG is read as stored:
baseline or progressive Huffman coding at 8 bits with 1, 3 or 4 components; one coded otherwise
is refused at the image (3092). A PNG is read in every form PNG gives: grey, grey with alpha, RGB,
RGBA and palette, at each of their bit depths (16 bits rounded to 8), with `tRNS` transparency,
interlaced or not; chunks that do not change how the picture looks (text, time, background,
histogram, suggested palettes and any other ancillary chunk) are read for nothing. An image's
colours are those its file states: an embedded ICC profile (a JPEG's, or a PNG's `iCCP`, which
overrides `sRGB`, `gAMA` and `cHRM`) is carried into PDF as it is, unless it is sRGB by its
colorimetry, which is what untagged pixels already are; a PNG's `gAMA`, with its `cHRM` if any, is
carried as calibrated colour, except a `gAMA` within 5% of 1/2.2 alone, which is sRGB; `sRGB` of any
intent is sRGB; a `cHRM` without `gAMA` is read for nothing. The preview shows each as the browser
colour-manages it. A profile that cannot be used, damaged or incomplete, for other colours than the
image's samples or of a kind PDF does not carry (3093), and a `gAMA` of zero or a `cHRM` that makes
no colours (3218), are refused at the image, as are an animated PNG (3219) and a `cICP` chunk
(3220). A TIFF is read as a baseline TIFF's first image (later pages of a multi-page file are
not shown): grey, RGB or CMYK samples of 8 or 16 bits, with alpha or without (stored straight or
premultiplied), in strips or tiles, uncompressed or compressed with LZW, ZIP (Deflate) or PackBits,
with or without a predictor, in either byte order; its ICC profile is carried as a JPEG's is, and
PDF output keeps its samples at their depth, a CMYK file's as its inks. A TIFF holding JPEG data
(3221), compressed otherwise (CCITT fax, LZMA, Zstandard, WebP or an old LZW; 3222) or of another
form (a palette, bilevel, floating-point, YCbCr or Lab image, a BigTIFF; 3223) is refused at the
image. Any image file whose bytes end before
its picture does, as a copy cut short leaves it (3215), whose data is damaged (3216) or that
needs more memory to decode than the computer could give it (3217; an image has no fixed size
limit) is refused at the image naming it
([LIVE_PUBLISHING](LIVE_PUBLISHING.md#immutable-image-paint)).

A PDF places one of its pages whole: `\image("leaflet.pdf", x:, y:, pdf-page: 2, pdf-box: trim)`.
`pdf-page:` is a whole number from 1 (default 1) and `pdf-box:` the page's `crop` box (the default),
`art`, `trim`, `bleed` or `media` box, an absent crop box being the media box and an absent other
box the crop box, each within the media box. Its natural size is that box as the page is shown,
after its own rotation, in points (72 per inch), exactly. PDF output places the page itself, its
drawing and text as they are; the preview, which renders no PDF, draws its box with the file's
name, the page and "placed PDF pages paint in PDF output only". A placed page must embed its fonts.
Refused at the image: a damaged or encrypted file (3097, 3098), a filter the reader does not decode
(3099), annotations (3100) or optional content (3101) on the page, a font not embedded (3102), a page
past the document's (3103), past the reader's bounds (3104), what it does not read (a version after
1.7, a user unit, a rotation not a multiple of 90, an external stream; 3105), and `pdf-page:` or
`pdf-box:` written otherwise or on a PNG, JPEG or TIFF (3106).

An SVG is a drawing, read into the editor's own paint, so the page shows what the PDF prints:
shapes (`path` with every command, `rect`, `circle`, `ellipse`, `line`, `polyline`, `polygon`) in
groups, fill and stroke (colours, linear and radial gradients), opacity, fill rules, widths, caps,
joins, miter limits and dashes, `transform` lists, `viewBox` and `preserveAspectRatio`, and clip
paths of one shape; presentation attributes and the `style` attribute. Its natural size is its
`width` and `height` in absolute units, a unit-less number being CSS pixels of 1/96 inch; a missing
one follows the `viewBox`'s aspect, and both missing are the `viewBox`'s size in pixels. Refused at
the image: XML or SVG that does not read, with a DTD or an encoding other than UTF-8 (3108);
scripts and event attributes (3109); a reference outside the file (3110); `image` and
`foreignObject` (3111); filters and masks (3112); style sheets (3113); animation (3114); `text`
(3115: convert text to outlines); what is not drawn, among them `use`, `symbol`, `marker`,
`pattern`, a nested `svg`, visibility, a dash offset, gradient spreads, focal points and stop
opacity, percentage and font-relative lengths, and attributes it does not know (3116); no size
(3117); past the reader's bounds (3118).

Images naming one path share its bytes. `sha256:` is optional and verifies: any other bytes at the
path refuse at that image, as does a second image pinning the same path to other bytes. A missing
file and a changed pin are located at the image naming it, exit 5 in `litryn compile`, and listed in
Dependencies with a way to supply the file. Nothing searches for a file elsewhere: not beside the
source's old location, not in a previous session, not by name. Paths are relative to the project.
See
[LIVE_PUBLISHING](LIVE_PUBLISHING.md#what-a-shared-value-invalidates) for what a change reaches.

## Fonts

```litryn
\font("House Serif", file: "fonts/HouseSerif-Regular.ttf")
\font("House Serif", file: "fonts/HouseSerif-Bold.ttf", weight: 700, sha256: "...")
\font("Notes", file: "fonts/Notes-Italic.otf", italic: true)

\style(basic, font-family: "House Serif")
\document(style: basic)
```

`\font` declares one real face of a family: its subject, written first, is the family name `font-family`
selects; `file:` locates the face by the same rule as an image's file, ending in `.ttf` or `.otf`; `weight:` is
400 (default) or 700 and `italic:` a Boolean (default false), and `sha256:` optionally pins it. A document has as many faces as it declares (no ceiling), and a family states each face once. A library's reach the documents using it.

**Selection is exact.** Text asks for a family, weight and style. A family without that face, or a face without the text's
characters, is a located `missing font` refusal, exit 5: there is no synthetic bold or italic, no fallback to
another family and no search of the system. Variable and color fonts are refused when opened.

**One rule on every host.** A document declaring any `\font` composes with those faces alone. A document declaring
none uses the host's bundled family, Tinos, by that name, also when it names no family at all: the
`--font-dir` directory, the project's profile fonts or the editor's assets. Which faces exist, and in what order,
decides face identities in output, so the same source and files give the same output in a directory, a project or an editor session, and no earlier session or installed font takes part. An editor session holds up to eight different sets of faces, since a publication it holds may still read one; a further set refuses until the document is reopened.

## Project-local libraries

```litryn
\use(house, file: "styles/house.litryn")

\paginate(article){
\house.note(kind: "Finding"){Authored text inside a library command stays this document's.}
}
```

A direct-root `\use` names a qualifier and a file. Its subject, written first, is a one-segment
Symbol chosen by the document. `file:` is relative to the project (the input's directory for
`litryn compile`): `/`-separated ASCII segments of letters, digits, `.`, `_` and `-`, ending
in `.litryn`, with no `.`, `..`, leading `/` or backslash, under 256 bytes. A document uses as
many libraries as it declares (no ceiling, ROADMAP D11). There is no `as:`, since the subject is already the local name, and a
library cannot `\use` another: depth is one.

**A library file is ordinary source admitting only declarations:** `\style`,
`\let`, `\command`, one `\lua` of helpers and `\font`. Prose, pages, paginates, stories, frames,
`\document` and `\use` refuse with a diagnostic located in the library's own bytes. Each file
keeps its own Source, syntax and authored result under its own identity; nothing is
concatenated, and offsets in a report never cross files.

**Everything is qualified.** A style `body` in that file is `house.body` for `style:`,
`base:`, `\format`, `\block`; a value `gap` is `house.gap` in arithmetic; a command
`note` is `\house.note{...}`. There is
no unqualified access, so a library's names can never collide with the document's. The only
collision is a repeated qualifier or a repeated path, diagnosed at the second `\use`;
identical `\use` declarations (same qualifier, path and pin), as a book's files may repeat, are one. An
undeclared qualifier is an ordinary unknown command or undeclared reference. A document style
may build on a library's: `\style(heading-1, for: \heading(level: 1), base: house.lead)`,
and a library's own `for:` styles style the document's elements below the document's. Inside a library, its own names are unqualified: `base: body`,
`doc.format({style= 'body', ...})`, `\command(note, ...)`, and its Lua's `stroke = 'rule'`
names its own `\let(rule: …)`.

**Its values and styles are the document's kinds.** A library's `\let` declares what a
document's does: lengths, colours of every space and spot inks, gradients, lines, strings,
records and lists, read qualified wherever their kind is (`fill: house.rust`, `stroke:
house.rule`, `\house.edition` as text). A record's field is `house.card.width`, and a field may
hold a colour, a line or a string as well as a number. A library's spot ink is the document's ink
of that name: one ink however many files name it, and a name has one fallback, so the
document's colour naming a library's spot with another fallback is problem 3059 where it is
written, and a library's spot named like an earlier library's with another fallback is problem
3195 at its `\use`. A library's styles take every text property a document's do, OpenType properties,
`tracking`, `math-font`, colours, lines, `text-stroke` and `overprint` included, and its `for:` styles of notes number and
mark the document's notes. Its outlines are drawn, combined, clip and shape frames by their
qualified names, `\house.seal(x: 5in)` and `clip: house.seal` ([AUTHORING](AUTHORING.md#geometry-values-and-clipping)). Its styles do
not yet set the paragraph box or serve as object styles (refused in the library's bytes).

**Writable and immutable.** Without `sha256:`, the library is a writable project source: its
edits flow to every document using it, and only a portable project pins its bytes. With
`\use(x, file: "...", sha256: "<64 hex>")` it is an immutable dependency: different
bytes refuse at the `\use`, whatever the host. Both are resolved fresh on every graph build:
a library edit takes effect on the next prepare. Parsed files are cached by digest, so editing
a document never re-parses its libraries and identical bytes parse once.

**Trust.** Parsing, Open, inspection and completion read declarations and run nothing. A
used library's Lua runs only under the document's explicit grant, in its own fresh VM per
call: a call loads exactly its owner's setup, so libraries share no state with one another
or the document. A setup is only run when one of its commands is reached.

A dependency that cannot be resolved is a located refusal in the Problems list, and exit 5 in
`litryn compile` for a missing file or changed pin. Generated text from a library command is
read-only as usual; authored input a library's Lua passes through `doc.forward`, as the body
of `\house.note` does, is directly editable and its edits land in the document's own source.

## Books: included files

```litryn
\document(size: a6, title: "The Lower Reach")
\paginate(opening){\heading(level: 1){The Lower Reach} \contents(depth: 1)}

\include("chapters/one.litryn")
\include("chapters/two.litryn")
```

`\include("path")` at the file root splices that project file's page producers, root stories and
declarations in place, as InDesign's books are made of chapter files (LANGUAGE_12 §7). Its one
subject is a path by the library rule above; it takes no other option and no body, and stands
nowhere but the root (3123). Producers appear in reading order and produce pages in that order,
an included file's where its `\include` stands, so page numbers, counters, `\ref`, `\contents`
and page references continue across the files: the book composes as the same text written in
one file does, to the same PDF bytes.

**Each file keeps its own Source.** An included file is a `.litryn` project file as a library
is, supplied the same ways (the input's directory for `litryn compile`, Open with files, the
gallery); the declaration naming a file decides what it may hold, so one file may be used by
neither, either or both. The document is lowered with its included files into one authored
result in which every origin stands in its own file's bytes: an offset in an included file is
never an offset of the main file, and the main file alone is what its session's Source and
journal hold.

**Names.** Declarations share one namespace across the files and element ids another, as in one
file: a duplicate is the ordinary refusal, located in whichever file holds the later one.
`\document` belongs to the main file (3125). Trust is one grant for the book: it covers the main
file, every file of the book and every library they use, and asking for it names each file that
holds Lua. Any file of the book may hold Lua: a `\lua` setup and Lua `\command`s in an included
file evaluate as the same text written in the main file does, each read from its own file, and a
command declared in one file is called in any other. The book has one Lua state and at most one
root `\lua` setup, as one file has: a second, in whichever file, refuses there ("a document has at
most one root \lua setup"). A setup that does not compile, or a call that fails, is located in its
own file (`litryn compile` prints `chapters/one.litryn:3:24: command evaluation refused: …`; the
editor locates it at that file's `\include` with its line and column).

**Nesting.** An included file may `\include` at its root in turn: files splice depth first in
reading order, a nested file's producers standing where its `\include` stands in its parent. A
file that names a file of its own chain closes a cycle and refuses at that `\include` (3126),
the chain named (`the main file > chapters/one.litryn > chapters/two.litryn >
chapters/one.litryn`); the same file included twice anywhere in the book refuses at the second
`\include` (3124); a book holds at most 256 files, each at most 16 includes below the main file
(3156). A refusal inside a nested file is located at the main file's `\include` leading to it,
with that file's own path, line and column. A missing file, or one whose own syntax refuses, is
located at its `\include`; a problem inside an included file is reported with that file's own
path, line and column (`litryn compile` prints `chapters/one.litryn:3:5: ...`; the editor locates
it at the `\include`).

**Editing.** A session over the main file shows and inspects every file's pages and edits the
main file's own content from its preview as one file's is: its stories' text and formats, its
settings and styles, its frames, graphics, boxes, decorations, flows, figures, shared values and
their fixes, new frames on its pages, new pages (after its own last declaration), fonts it
declares and its labels (a page tree action, a page order, an image placed or moved and frame
fitting refuse from a book's preview for now: edit those in Source). Another file's text has no caret there, and an edit of another
file's record refuses; an included file is edited in its own session (EDITOR_APP), opened within
its book: that session's Source is the included file, and it composes the whole book with its
own bytes in place, reading the main file and the other files as they were when it opened, so
the main file's names, styles and numbers apply and its pages stand in their book positions; it
edits its own content, and another file only where a rename of its own label reaches it. A main file that no longer includes it refuses
(3157); a problem in the main file or another file stands at its start, naming that file.
Renaming a label of the session's own file renames every `\ref` and `\link` to it in the other
files too: one edit over several files, committed together and undone in one step of that
session; another file's label is renamed in that file's session.

## Readable publications

Direct-root `\document`, `\use`, `\style`, `\let`, `\page`, `\paginate`, `\story` and
`\artwork` declarations describe pages, paginated text, stories for frames, shared values and
reusable geometry and compositions, and a page's or paginate's `decorations:` paints artworks on
its pages; `\frame`, `\image`, the [drawn shapes](AUTHORING.md#drawn-shapes) (`\rectangle`,
`\ellipse`, `\line`, `\path`, `\union`, `\intersect`, `\subtract`, and a declared outline written
as a command, `\lens(x:, y:, fill:)`) and `\group` are ordered children of a [page
tree](AUTHORING.md#the-page-tree) body (a `\page`, also one written alone in a paginate's text),
composed by the [visual model](AUTHORING.md#visual-composition). A geometry call written where a
value is expected, `\let(lens: \intersect{…})` or `clip: \ellipse(…)`, is an
[outline](AUTHORING.md#geometry-values-and-clipping), which paints nothing by itself. A `\path`
body holds only its segments, `\move`, `\to` and `\close`, which exist nowhere else; a boolean's
body holds only outlines. A shape's own coordinates have their origin at its `x` and `y`: a
`\line`'s `to:` and a path's segments are in them. A shape's `stroke:` is a
[line](AUTHORING.md#drawn-shapes): a paint, a `\let` line's name, or a record of the parts its
shape takes (`paint`, `width`, `dash`, `cap`, `join`, `align`, arrowheads `start` and `end`).
`corner:` rounds a `\rectangle`, drawn or as an outline, and a `\frame`: one length or a record of
`top-left`, `top-right`, `bottom-right` and `bottom-left`. On a box, a drawn `\rectangle` or a
`\frame`, `stroke:` may also be a record of its [edges](AUTHORING.md#drawn-shapes),
`(top:, right:, bottom:, left:)`, each a line; an edge not written is not stroked, and at a
rounded corner an edge's line runs along the corner's arc to its middle. A frame has its own `fill:`, `stroke:`
and `corner:`, [painted behind its text](AUTHORING.md#a-frames-own-paint) and never passed to it. A `\paginate` body is its text. Text and Content have no
meaning at the root: they belong in a `\paginate`, a `\story` or another construct that
receives them, and are otherwise refused at their own bytes without running anything.
A text owner takes no `style:`: text that starts in another style is wrapped in
`\block(style, …){…}`, which may hold headings and other blocks. `\document` holds the
document's defaults, layers, reading order and identity, never content. See [AUTHORING](AUTHORING.md) for
the closed surface, defaults, continuation, name resolution and source ownership.
This uses the existing command/Content grammar. A field a declaration does not have is refused
at its own bytes, and Open never rewrites source.
