# The Litryn language

This is the one specification of the Litryn source language. Sections 1 to 12 state the
language; the subsections under them give each part's exact behaviour in the engine and the
editor. An item the engine does not build is marked **not implemented** where it is stated,
and [STATUS](STATUS.md) lists it; such source is refused with a located diagnostic, never
reinterpreted. Each such mark carries, in a comment, a sample its refusal is proved on
(`tests/language_claims.mjs`; in a table row a sample's `|` is written `\|`); each refusal row names its problem's code, a stated range is the
[VALUE_MATRIX](VALUE_MATRIX.md)'s and a form row lists every option its command takes and no
other (`tools/spec_checks.py`). Other contracts own their parts: [FRONTEND](FRONTEND.md) the exact tokens, the grammar,
the syntax tree, lowering and the authored model, [PUBLISHING](PUBLISHING.md#values-and-quantities) exact
values, [VALUE_MATRIX](VALUE_MATRIX.md) which value each property admits, and
[PUBLISHING](PUBLISHING.md#document-model) the document model of pages, frames and stories.

Scope: the workflow of InDesign and Affinity Publisher (pages, frames, threaded stories,
parent items, layers, styles); from LaTeX, the writing features (meaning-based markup,
maths, automatic numbering, cross-references, footnotes) and the readable command syntax.

Litryn stores source bytes exactly. Parsing is lossless and non-executing; explicit
native evaluation produces a derived document. Invalid or unsupported input remains editable in
source and receives diagnostics rather than being rewritten.

## 1. Principles

Every rule below follows from one of these. A proposal that breaks one needs an explicit,
recorded reason.

| | Principle | What it rules out |
| --- | --- | --- |
| P1 | **One owner per operation.** Each capability is written in exactly one place. Documented short forms are the one exception, and each is exactly one longer form: `\strike`, `\underline` and `\color` are `\format(strike: true)`, `\format(underline: true)` and `\format(color: …)`, `\align` is `\block(align: …)`, and `\frame(…){text}` is a story through that one frame. | The same effect available on several commands. |
| P2 | **Compose fundamentals.** If a few fundamental commands combine into an effect, no command gets an option for it. | Option lists that grow per object kind. |
| P3 | **Flat by default.** Independent settings are plain options (`width`, `columns`, `gutter`, `wrap-gap`). Records only for values whose parts mean nothing alone (a colour, a point: `origin`) and for edges, corners, lines and ranges (`margin: (inside: 20mm)`, `stroke: (paint: rust, width: 0.5pt)`, `stroke: (top: ink)`, `word-spacing: (max: 150%)`, `shadow: (blur: 3mm)`), which merge by name. Families share a first word: `wrap-…`, `column-…`, `hyphenate-…`, `path-…`. | Nested records to set one independent thing; families named inconsistently; one kind of value spelled several ways. |
| P4 | **Writing reads like writing.** Semantic commands are short and LaTeX-like; prose never needs a property bag; common source stays short. | HTML-like tag and attribute soup. |
| P5 | **A name means one thing everywhere**, with one type. | `layout` as both a command and an option; `none` meaning "off" in one place and "jump" in another. |
| P6 | **Reuse whole things by name.** Styles, values, artworks and commands are declared with a name and used whole. A use varies only through what the thing offers: inputs, a style's `base`, options. | Overrides of a reused thing's parts; hidden linked state. |
| P7 | **Omission is the documented default.** Where no default means anything, the option is required. `()` is the empty option list, accepted on any command: it sets nothing, so it means exactly what omitting the options does. | `auto` spellings, arbitrary sizes. |
| P8 | **Refer to a thing by writing it.** A call can stand as a value: `clip: \ellipse(…)`, `for: \heading(level: 2)`. | Parallel record spellings such as `(kind: ellipse)`; role strings such as `heading-2`. |
| P9 | **Separate operations are separate commands.** An option is a setting of one operation, never a switch between operations; neither is the layout of the source. | `op: intersect`, `block: true`, a command whose meaning depends on standing alone on its lines, `data: "M0 0 L…"`. |
| P10 | **Source and release decide the pages.** The language holds exactly what decides what appears on the pages. The Litryn release (its bundled fonts, hyphenation patterns, shaping and line-breaking data) is chosen in the editor or project settings, or `litryn compile --release 2026.1`, as a LaTeX user chooses a compiler; it is never written in the document. The GUI copies and performs one-time actions that write ordinary source; workspace state never changes the pages. How pages are written out (PDF standard, compression, marks, page range) is a tool setting, not language. The same source and release give the same pages on every machine. The one other input is a date, read only where the source writes `\today` and no `date:` fixes it; it is given to the composition, never read from a clock by the language. The document's identity (title, author, description, keywords) is part of its output. | Hidden template, preset or layer state; output that depends on the machine, or on a date the source did not ask for; release or export settings in the document. |
| P11 | **Professional parity.** Anything a designer can produce in InDesign or Affinity Publisher can be expressed. The GUI may own the workflow; the source must express the result. | Simplifications that make a known layout impossible. |
| P12 | **Two models, one boundary.** Both are InDesign and Affinity workflows: `\paginate` is auto-flowing text (a primary text frame with smart text reflow); `\page`, `\frame` and `\story` are designed pages with threaded frames. They meet only at explicit points (§4). | Bridges that need special rules. |

## 2. Syntax in one screen

```
\name(subject, option: value, other: value){body}
\name[[literal text, nothing inside is markup]]
\let(ink: (c: 0%, m: 0%, y: 0%, k: 100%))   -- a comment after code
-- a comment line, also in text
Inline math \(a^2 + b^2 = c^2\), and H_{2}O, m^{2} or 1^{st} in ordinary text.
```

- A command's subject is written first, without its name; every other value is named
  ([the command rule](#names)). Options are unordered and optional; a duplicate is an error. At
  most one body follows. Spaces, tabs and one line break may precede its opening brace, as in
  `\strong {word}`. Options must touch the name and a literal group must touch the name or options.
- A declared name is used by writing it as a command, `\edition`, `\tag(x: 5mm){Methods}`; in
  option values it stays bare, `fill: rust` ([Names](#names)).
- Values: lengths (`15mm`, `11pt`), percentages, angles (`8deg`), numbers, strings, booleans,
  symbols (`cover`), records `(top: 2mm, bottom: 4mm)`, lists `[a, b]` (one item may stand
  alone, `through: column`) and calls (`\ellipse(width: 20mm, height: 10mm)`). Units: `mm`, `cm`, `in`, `pt` (1/72 in), `pc` (pica,
  12 pt), `em`, and `fr` in table column widths. Arithmetic on quantities is exact; a binary `+`
  or `-` needs spaces (`a - 5mm`), a leading minus is a sign (`-5mm`). The value grammar is §12
  "Values".
- `[[ … ]]` (or `[=[ … ]=]` when the text holds `]]`) encloses text exactly, as a body or an
  option value, unbalanced braces included; in prose `[[` is ordinary text
  ([Literal text](#literal-text)).
- An option takes no text in braces (problem 21), except a page's `header:` and `footer:`
  ([Headers and footers](#headers-and-footers)).
- Text has no markup besides commands and these: a blank line separates paragraphs; `\( … \)`
  is inline maths; in prose `^` and `_` before a `{…}` group make a superscript or subscript
  (`H_{2}O`, `1^{st}`) and are ordinary characters anywhere else, so `field_notes.txt` is safe;
  inside `\row` a `|` separates cells. Comments and escapes follow.
- The file root holds declarations and page producers only; text belongs to a text owner (§7).
- Exact token rules: §12 "Tokens" and [FRONTEND](FRONTEND.md#grammar).

### Comments and escapes

`--` is the one comment, and every comment ends with its line. In code `--` starts a comment
anywhere on a line: at the root, in option lists, and between the parts of a body that holds parts
and never text (the objects of a `\page`, `\spread`, `\group` or `\artwork`, the items of a
`\list`, the rows of a `\table`, a `\figure`'s picture and caption, a `\path`'s segments, the shapes
of a `\union`, `\intersect` or `\subtract`). In text, a `\row`'s cells included, it starts one only
as a line's first characters, after any spaces or tabs, and only when a space, a tab or the line's
end follows; any other `--`, as in `tool --help`, is text. Where typing would leave `-- ` at a
line's start, the editor writes `\--`.

In text, a backslash before punctuation writes that character: `\\` a backslash, `\{` and `\}`
braces, `\^`, `\_` and `\|`. `\--` writes two hyphens, and `\-` is a discretionary
hyphen. `--` and `---` are never turned into dashes: type – and — directly. `$` is ordinary
text. `\newline` is the line break in text; a character that ends a line (U+0085, U+2028 or
U+2029), as pasted text may hold, breaks it there too. Maths is LaTeX's notation: there `\\` ends
a row and `~` is a word space ([Maths](#maths)).

## 3. The vocabulary

Litryn has sixty-eight built-in commands, each with one entry. Most documents use a dozen.

| Command | What it does | Chapter |
| --- | --- | --- |
| `\let` | Gives names to values, such as colours, lengths and lines, to use anywhere. | §3 |
| `\frame` | A box that holds text: its own, or part of a story's. | §5 |
| `\image` | A picture from a file: PNG, JPEG, TIFF, PDF or SVG. | §5 |
| `\rectangle` | Draws a rectangle, or describes one as an outline. | §5 |
| `\ellipse` | Draws an ellipse, or describes one as an outline. | §5 |
| `\line` | Draws a line, straight or with right angles, and its label beside it. | §5 |
| `\path` | Draws any outline from straight and curved pieces. | §5 |
| `\move` | Starts a part of the path at a point. | §5 |
| `\to` | Goes on to a point, straight, or curved through `via`. | §5 |
| `\close` | Goes back to where this part of the path started. | §5 |
| `\union` | Joins outlines into one. | §5 |
| `\intersect` | Keeps only where all the outlines overlap. | §5 |
| `\subtract` | Cuts the later outlines out of the first. | §5 |
| `\artwork` | A drawing declared once and placed wherever its name is written. | §5 |
| `\body` | The text given to the artwork that is being placed. | §5 |
| `\choice` | An artwork's or command's input that takes one of a few values. | §5 |
| `\group` | Arranges, scales, turns, clips or blends the objects in it as one. | §5 |
| `\linear-gradient` | A paint that changes from colour to colour along a line. | §5 |
| `\radial-gradient` | A paint that changes from colour to colour outwards from the middle. | §5 |
| `\tint` | A lighter share of a colour. | §5 |
| `\style` | A named set of options that text and objects can share. | §6 |
| `\font` | Makes a font file of the project usable by name. | §6 |
| `\document` | Settings of the whole document: its pages, text defaults, layers and title. | §7 |
| `\paginate` | Running text that makes as many pages as it needs. | §7 |
| `\page` | One page designed by hand, holding frames, pictures and shapes. | §7 |
| `\spread` | Two or more pages shown together, with objects across them. | §7 |
| `\story` | Text that runs through the frames you name, in their order. | §7 |
| `\use` | Takes in a library of styles, values, commands and artworks. | §7 |
| `\include` | Takes in another file of the document, such as a chapter. | §7 |
| `\heading` | A heading, which contents and references can pick up. | §8 |
| `\emph` | Emphasis: italic unless a style says otherwise. | §8 |
| `\strong` | Importance: bold unless a style says otherwise. | §8 |
| `\strike` | Draws a line through the text. | §8 |
| `\underline` | Draws a line under the text. | §8 |
| `\color` | Colours the text. | §8 |
| `\format` | Sets text options for words within a paragraph. | §8 |
| `\block` | Sets options for whole paragraphs, and can draw a box round them. | §8 |
| `\align` | Sets how the lines of whole paragraphs align. | §8 |
| `\quote` | A quotation set apart as its own paragraphs. | §8 |
| `\title` | The document's title, written where it is printed. | §8 |
| `\author` | An author of the document, written where the name is printed. | §8 |
| `\list` | A bulleted or numbered list of items. | §8 |
| `\item` | One item of a list. | §8 |
| `\link` | Text that leads to an address or to a place in the document. | §8 |
| `\ref` | Writes the number, title or page of another place in the document. | §8 |
| `\verb` | Text within a line shown exactly as written. | §8 |
| `\verbatim` | Lines shown exactly as written, such as a program. | §8 |
| `\equation` | Maths on lines of its own. | §8 |
| `\figure` | A numbered picture with a caption, which moves with its text. | §8 |
| `\caption` | The text that describes a figure or a table. | §8 |
| `\table` | A table of rows and cells. | §8 |
| `\row` | One row of a table, its cells separated by upright bars. | §8 |
| `\cell` | One cell of a table that needs options of its own. | §8 |
| `\contents` | A table of contents, or a list of figures or tables, made for you. | §8 |
| `\footnote` | A note at the foot of the column. | §8 |
| `\endnote` | A note collected where `\endnotes` stands. | §8 |
| `\endnotes` | Where the endnotes written before it are printed. | §8 |
| `\space` | A space of a chosen width, such as `thin`. | §8 |
| `\newline` | Starts a new line in the same paragraph. | §8 |
| `\tab` | Goes to the next tab stop. | §8 |
| `\nobreak` | Keeps words on one line. | §8 |
| `\blankline` | An empty paragraph. | §8 |
| `\break` | Starts the next paragraph in a new column, frame or page. | §8 |
| `\page-number` | The number of the page it stands on. | §8 |
| `\page-count` | The number of the last page. | §8 |
| `\today` | The document's date, or the day it is set, in the language of the text. | §8 |
| `\command` | Declares a command of your own: a value worked out from inputs, or Lua. | §9 |
| `\lua` | Lua functions that the document's own commands share. | §9 |

An entry opens with its form row, which gives the command's subject first (a command with none
takes named values only), and its options table, generated from the
[value matrix](VALUE_MATRIX.md).

`inputs:` is one grammar on `\artwork` and `\command`: a value is a default whose type is the
input's (`tone: sand`, a list default `dash: [3pt, 2pt]`), a type name means required
(`depth: length`; the closed set is §12), and `\choice([left, right])` is a choice whose first
value is the default ([Names](#names)).

### Values

Values are strings, booleans, quantities, percentages, symbols, records, lists and Content (the
kind of a text value). Each option admits only what its row in the [value matrix](VALUE_MATRIX.md)
lists, checking kinds, ranges and arithmetic, and refuses anything else where it is written. A
bare word is read by the option it stands in ([Names](#names)). [PUBLISHING](PUBLISHING.md) gives
exact arithmetic and unit meanings. A number can also be read through a
[shared value](PUBLISHING.md#shared-values), `\let(margin: 0.75in)`, wherever the value matrix
says so.

**Lists.** Where an option takes a list, one item may be written alone: `through: column` is
`through: [column]`, `decorations: folio` is `decorations: [folio]`, as `font-family: "Tinos"` is a
list of one family. `[]` is the empty list, and two or more items need brackets; the
[value matrix](VALUE_MATRIX.md#one-item-lists) records each option. The rule is an option's: a
`\let` value is the list or the single value written. The editor writes one item alone wherever
it writes a list of one, and leaves a list it does not change as it is written.

**`none` switches off** what takes a line, a paint, an artwork or a choice, whoever wrote it: the
style, the text around it, the paginate or the document. So `\format(underline: none){…}` inside an
underlined text is not underlined, `\block(span: none){…}` stands in its own column in a style that
spans, and `\page(plan, decorations: none){…}` paints no artwork. An option of `true` or `false`
takes `false`.

### \let

| Command | Options | Meaning |
| --- | --- | --- |
| `\let` | its options are the names: `\let(ink: (…), rust: (…), edition: "Third edition")` | Named values: lengths, colours, tints, gradients, lines, records, lists, strings or geometry. |

<!-- options: value, declared outline -->
| Context | Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- | --- |
| value | `value` | What the name stands for. | a quantity expression over numbers, angles and other shared values; em and percent stay unresolved until a field reads them; a string or a number, shown as text where its name is written as a command; a record, its fields read as `name.field`; a list; or a geometry call, an outline drawn by writing its name as a command | required | the field that reads it | no |
| declared outline | `x` | How far right of its page's or group's left edge it stands. | a signed absolute Length, in the parent's coordinates: where a declared outline is drawn, `\lens(x:, y:, fill:)`, its own origin; 0in when omitted | `0in` | — | no |
| declared outline | `y` | How far below its page's or group's top edge it stands. | a signed absolute Length, in the parent's coordinates: where a declared outline is drawn, `\lens(x:, y:, fill:)`, its own origin; 0in when omitted | `0in` | — | no |
<!-- options:end -->

`\let` names values for the document to use by name: a colour or a line, a length, a record, a
list, a string, or an outline.

```litryn
\let(sand: #decda0, hairline: (paint: black, width: 0.25pt),
     edition: "Third edition", badge: \ellipse(width: 8mm, height: 8mm))
\page(cover){
  \badge(x: 62mm, y: 10mm, fill: sand, stroke: hairline)
  \frame(x: 18mm, y: 30mm, width: 80mm){\edition}
}
```

#### Exact behaviour

Each option declares one name, used as [Names](#names) says; a record's fields are read as
`name.field`.

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| A field it lacks | 3173 | `name.field` reading a field its record lacks, or a field of a value that is no record |
| A value reaching itself | 3030 | through the values it reads, at the declaration |
| An outline built from itself | 3402 | directly or through other outlines: the outline left out |
| No outline of this name | 3404 | an option naming no declared outline: the option left out |

### Names

**The command rule.** A command's subject is written first without its name, or anywhere by its
one name: `\equation(eq)` is `\equation(id: eq)`. Every other value is named. The subject's name
is

- `id` for an element: `\frame(col-1, …)`, `\heading(method, level: 2){…}`;
- `name` for a declaration: `\style(body, …)`, `\artwork(header)`, `\command(measured, …)`;
- `target` for a reference: `\ref(wall)`, `\link("https://…")`;
- the value's own name where a command applies one value: `file` (`\image("wall.jpg")`,
  `\include("chapters/one.litryn")`), `family` (`\font("House Serif", …)`), `library`
  (`\use(house, …)`), `of` (`\contents(\heading, …)`), `style` (`\format(smallcaps)`,
  `\block(callout)`), `color` (`\color(rust)`, `\tint(rust, amount: 40%)`, or a colour
  written out, `\color(#c80000)`, `\color(r: 200, g: 0, b: 0)`), `align` (`\align(center)`), `kind` (`\space(thin)`), `stops`
  (`\linear-gradient([harbour-blue, sand], angle: 90deg)`) and `values` (`\choice([left, right])`).

Everything else is named: `\style(for: \heading(level: 2), …)`, `\list(kind: numbered)`. A `\let`
has no subject: its options are the names it declares. A `\command` names its subject with
`subject:`, and a call names it by that input's name or writes it first. The editor writes the
short form.

**A declared name is used by writing it as a command.** An artwork is placed,
`\tag(x: 5mm){Methods}`; a `\let` string or number is shown as text, `\edition`; a `\let` outline
is drawn, `\badge(x: 62mm, fill: sand)`; a command is called, `\gutter(2)`. In option values names
stay bare: `fill: rust`.

A bare name is read by the option it stands in: it is that option's word when the option takes
it (each option's words are its row's in the [value matrix](VALUE_MATRIX.md); `none`, `true` and
`false` are literals everywhere), and otherwise a declared name. So `\style(title, …)` and
`\ref(intro, show: title)` live side by side: `show:` reads its word `title`, and `style:` reads
the style, since no option that reads a style's name takes a word. The same holds for artworks,
layers and an element's id.

A clash is decided at the declaration, by kind: a name that an option reading names of its kind
would read as its own word is refused at the name: a colour, gradient, line or record named
`black`, `white`, `paper` or `registration`, a length named `column`, `text`, `ascent`,
`cap-height`, `x-height` or `leading` (`box-width:`, `first-baseline:`), a number named `all`
(`span:`), an outline named `bounds` or `outline` (`clip:`), and likewise an artwork input by its
kind (a Boolean input named `toggle`, a `\choice` of words taking another word of the option that
takes its first word). Any other name is free: `\let(center: 5mm)` is an ordinary declaration,
and `align: center` still reads its word.

A `\choice` lists words or values, not both: entries that are declared names or values written out
make a choice of values (`\choice([narrow, wide])` over two `\let` lengths), any other names a
choice of words (`\choice([left, right])`).

| Namespace | Holds | May collide with |
| --- | --- | --- |
| Declarations | the names a `\let` lists, `\style`, `\artwork`, `\command`, `\use` | nothing in it; an artwork, an outline or a command is not named like a built-in command (the list above) or a name §9 sets aside: one list for every declaration |
| Element ids | frames, shapes, pictures, groups and artworks' uses on pages, stories, paginates, pages, headings, figures, equations, tables, list items, footnotes, endnotes | a declaration's name; ids inside an artwork, or in one drawing set in text, are private to it |
| Words | each option's own, the colours `black`, `white`, `paper` and `registration`, the type names of `inputs:` | a declaration only where an option reading names of its kind takes the same word |
| The release's declarations | the colours `red`, `green`, `blue`, `cyan`, `magenta`, `yellow` and `gray` | anything: a document's declaration of the name replaces it, and so does a library's in the library |
| Qualified names | `house.name` (a library's), `name.field` (a record's field) | none: the prefix decides |

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| The subject written twice | 3330 | first and by its name, or by its name twice: at the second, which is left out |
| A second value without a name | 3314 | at that value |
| A declared name taken twice | 3168 | at the later declaration, a `\let` value named like a `\use` among them |
| An element id taken twice | 3271 | at the later one's id, which is left out: the element stays, and references reach the first |
| A name its option would read as a word | 3272 | at the declaration or artwork input |
| A `\choice` mixing words and values | 3365 | at the `\choice` |
| An artwork or outline named like a built-in command | 3048 | at the name |

## 4. The two models and how they meet

**Flow (`\paginate`).** You write text; pages appear as the text needs them. You describe the
pages, never place them (`size`, `margin`, `columns`, `decorations`, …); the text area of every
generated page is the margin box, divided into `columns`, and they hold nothing authored except
decorations, InDesign's parent-page items.

**Design (`\page`, `\frame`, `\story`).** You design each page; a story's text runs through the
frames its `through:` route lists, of any shape, on any page. Text that fits one frame is written in
the frame itself: `\frame(x: …, y: …){…}`.

**Rules where they meet:**

1. **The document is a sequence of page producers.** At the root, `\page`, `\spread`,
   `\paginate` and `\include` appear in reading order and produce pages in that order; the
   side of page 1 is [`\document`'s](#document) `first-page`.
2. **A paginate starts on a new page.** A side break ([`break-before`](#style)) on its first
   heading or paragraph opens it on that side, and may insert one blank page. A break the
   current position already satisfies does nothing.
3. **A page written inside a paginate is inserted after the page on which its position in
   the text falls**, which fills normally; the text continues on the next generated page. **A
   spread inside a paginate** follows once a left page is next, text filling generated pages until
   then. **At the root**, a spread starts on a left page, after one inserted blank page if needed.
   Inserted pages inherit the paginate's settings and are designed with the full visual model.
4. **Each frame has exactly one text owner**: a `\story`, or its own body. A paginate never
   fills authored frames, and a story never continues onto generated pages. The two never
   share text.
5. **To change page settings partway, start another paginate.** Headings, numbering and
   references continue across producers in reading order.
6. **Settings inherit downward:** [`\document`](#document) → `\paginate` / `\page` → inserted
   pages; pages in a spread inherit from the document or the paginate that holds the spread.
   Nearest wins per option; records such as `margin`, `decorations`, `header` and `footer` merge by
   key, and a `decorations` list or one header or footer sets every key.
   `binding` and `first-page` are `\document`'s alone.
7. **Sides and blank pages.** Without a binding pages have no sides (side breaks and side
   decorations need one), and spreads still place pages side by side. A blank page inserted by
   a side break or a spread carries no decorations, header or footer and is no problem.

Master pages, smart reflow of designed pages, page setup and presets are the GUI's, writing
ordinary source ([§10](#10-language-versus-gui)).

## 5. Visual composition

Leaves place and paint: `x`, `y` (or `area`), size and paint. **Everything else is
`\group`'s job**, in one fixed order:

1. arrange the children (`arrange`, `gap`) or keep their positions;
2. fit the arrangement into the group's box (`width`, `height`, `fit`, `content-align`);
3. clip (`clip`), then mask (`mask`);
4. the group's own transform (`x`, `y`, `rotation`, `scale`, `skew`, `origin`, or `matrix`);
5. effects (shadow, glow, `feather`), then `opacity`, then `blend`.

Effects come after the transform: shadow offsets are in page space, as in InDesign.

**Area.** `area:` sizes and places a rectangle, an ellipse, a frame or a top-level group to that
box of its page; an image or an artwork's use has none (a group fits it). In a spread, bleed
exists only on the spread's outer edges, so `area: bleed` stops at the spine. `header` and `footer`
are as wide as `margins` and stand in the top and bottom margin, from the trim to a third of that
margin from the text, so `\rectangle(area: header, fill: sand)` is a band behind a running head on
any paper.

**Geometry values.** `\rectangle`, `\ellipse`, `\path` and the boolean commands written where a
value is expected (`clip:`, `shape:`, `along:`, a `\let`) describe an outline and paint nothing.
A declared one is drawn by writing its name, `\lens(x: 5mm, fill: sand)`, also in a boolean's
body. Outlines fill non-zero; holes are made with `\subtract`.

**Paint.** `fill` (a box's) and `color` (text's) are the two paint properties. Inside a record,
what is painted is its `paint` part. **Every line is one kind of value**: `stroke`,
`column-rule`, `row-rule`, `underline`, `strike`, `overline` and `text-stroke` take a paint, a
`\let` line's name or a line record, whose parts each option's row lists; a record merges by part
with the default line, so `stroke: (width: 0.5pt)` on a shape, frame or table is thin and black.
Text lines also take `true`, the text's colour, and every line `none`. **Every box uses these names**: frames, rectangles,
tables, rows, cells and the paragraph box take `fill`, `stroke` (also an edge record,
`(top: ink, bottom: hairline)`) and `corner`. A drawn shape given neither a fill nor a stroke
draws a 1pt black outline, as a drawing program does: `\rectangle(width: 1in, height: 1in)` is
an outlined square. A fill drops the outline, so `fill: sand` is a plain sand shape. `stroke:
none` alone draws nothing, as a shape that only holds text off wants; `fill: none, stroke: none`
draws nothing and is warned of. `alt` belongs to the picture (`\image`, `\group`), not to
`\figure`.

<!-- options: a line -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `paint` | The colour or the gradient the line is drawn in. | a colour, a tint or a gradient, or none | black; the text's colour for a line of text | — | no |
| `width` | How thick the line is. | a positive absolute Length; a line of text's and `text-stroke`'s in em of the text's size too | 1pt; the font's own for a line of text | — | no |
| `dash` | How long its dashes and the gaps between them are. | a positive absolute Length, or a list of them, dash and gap in turn; `[]` is a whole line | `[]` | — | no |
| `cap` | How the ends of the line look. | butt, round or square | `butt` | — | no |
| `join` | How the corners of the line look. | miter (limit 4), round or bevel | `miter` | — | no |
| `position` | Whether the line lies inside, outside or on the outline. | inside, center or outside: inside or outside an outline whose every part is closed, outside a path's only when it is filled | `center` | — | no |
| `start` | The arrowhead at the line's start. | none, arrow, triangle, circle or bar, as `end`, at its start | `none` | — | no |
| `end` | The arrowhead at the line's end. | none, arrow, triangle, circle or bar: an arrowhead filled in the line's paint, sized from its width; on a path, at its open ends | `none` | — | no |
| `offset` | How far below the baseline the line's middle is; a negative length puts it above. | a signed Length, in em of the text's size too | where the font has that line | — | no |
| `skip` | Whether the line is cut where it would cross the letters. | a Boolean: cut round each glyph's ink it crosses, or `false`, whole | `true` | — | no |
<!-- options:end -->

**Colours.** RGB `(r:, g:, b:)` in sRGB, whole numbers from 0 to 255, or its short form: `#` and six
digits, two hexadecimal ones for each, so `#0a0ac8` is `(r: 10, g: 10, b: 200)` wherever a colour is
taken. Its letters may be capitals, the editor writes small ones, and any other number of digits is
an error (24) <!-- refused 24: \paginate(a){\color(#0ac){x}} -->. CMYK `(c:, m:, y:, k:)` in the document's
`cmyk-profile` (an ICC file; device CMYK without one); grey `(gray: 40%)`; Lab `(l:, a:, b:)`;
spot `(spot: "Name", fallback: (c:, m:, y:, k:))`, normally named with `\let`. Built-in: `black`
(K100; text in the built-in `black`, and only that, overprints its fill by default, as
InDesign's [Black]), `white`, `paper` (the document's `paper-color:`, white by default, painted
only where used as a paint) and `registration`; and, as if declared by the release, `red`, `green`
and `blue` (the RGB primaries), `cyan`, `magenta` and `yellow` (100% of one process ink) and `gray`
(50% black ink, so it prints on one plate as `black` does). `\let(red: #b4281e)` gives a document
its own.

**Anchored objects.** An `\image`, `\group`, use of an artwork, drawn shape, `\table` or
`\figure` written inside text is anchored there and moves with the text
([Anchored objects](#anchored-objects)). The anchor word is read where the call is written,
before any declaration is known: a call in text written `anchor: above`, `top` or `bottom` is a
block whatever it names, refused where a block cannot stand.

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| A drawn shape that paints nothing (warning) | 4001 | its fill and stroke both none, at the shape |
| An object wholly off its page (warning) | 4005 | past the bleed and slug of a page it is on, a decoration's objects too, at the object; not on a non-printing layer, nor a spread's own objects |
| Paint on an outline | 3016 | `fill`, `stroke` or `layer` on a geometry value, at the option |
| A page position in text | 3304 | `area` or `layer` on an object anchored in text, at the option |
| `align` or `span` without its anchor | 3440 | on an object in its line, in a margin or free: they need `anchor: above`, `top` or `bottom`; left out |
| A block out of its site | 3320 | an object in text anchored `above`, `top` or `bottom` inside a formatting command |

### \frame

| Command | Options | Meaning |
| --- | --- | --- |
| `\frame` | subject `id`, `x, y, width, height` or `area`; `shape` or `along`; `columns, gutter, column-balance, column-rule, inset, vertical-align, first-baseline, grow, wrap-ignore, fill, stroke, corner`, path options, wrap options, `style` (object style), `layer`; optional text body, and with it `text-style`, `footnote-rule` and `footnote-space` | A region that receives text: a story's, or its own body's. |

<!-- options: frame -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `footnote-rule` | The short line above the footnotes. | none, a colour (the rule's paint) or a record of `paint` (a colour), `width` (a positive absolute Length), `length` (a positive absolute Length, or `column`, the notes' measure) and `gap` (a nonnegative absolute Length), merging by part with the document's: the rule over each column's footnote area, `gap` above its first note | `(paint: black, width: 0.5pt, length: 30mm, gap: 4pt)` | — | the document |
| `footnote-space` | The space between the text and its footnotes. | a nonnegative absolute Length: the space between a column's text and its footnote area | `8pt` | — | the document |
| `shape` | An outline that the text fills, in place of a rectangle. | a geometry call or a declared outline's name, its text flowing inside it, in place of width and height; on a frame in a page's tree, its groups too, or in an artwork, with the inputs of the use it is drawn for | its box from x, y, width and height | — | no |
| `along` | A path that the text follows, in one line. | one open or closed path, a geometry call or a declared outline's name, its text set along it in one line, in place of width and height; on a frame in a page's tree, its groups too, or in an artwork, with the inputs of the use it is drawn for | no path | — | no |
| `path-side` | Which side of the path the text stands on. | top or bottom: the side of its path a frame on a path sets its line, bottom reading the path backwards; top when omitted; with along | `top` | — | no |
| `path-align` | Which part of the letters rests on the path. | baseline, center, ascender or descender: the line of its text standing on its path, its baseline, its ascender line (the text hangs from the path), its descender line or midway between those two; baseline when omitted; with along | `baseline` | — | no |
| `path-effect` | How the letters turn as they follow the path. | rainbow, skew, ribbon, stair or gravity: how each letter stands at its place, turned to its path, its verticals vertical, its horizontals horizontal, upright, or turned toward the centre of the path's bounds; rainbow when omitted; with along | `rainbow` | — | no |
| `path-start` | How far along the path the text starts. | a nonnegative absolute Length along its path, before path-end; zero, the path's start, when omitted; with along | `0in` | — | no |
| `path-end` | How far along the path the text ends. | a positive absolute Length along its path, after path-start and within its length; its length when omitted; with along | the path's length | — | no |
| `wrap-ignore` | Lets the frame's text run on where an object would push it aside. | a Boolean; false when omitted; true lets every wrap pass its text | `false` | — | no |
| `area` | Gives the frame the place and size of a part of its page, such as `margins`. | page, bleed, margins, header or footer: that box of its page | its box from x, y, width and height | — | no |
| `x` | How far right of its page's or group's left edge it stands. | a signed absolute Length, in the parent's coordinates, as every object's; 0in when omitted | `0in` | — | no |
| `y` | How far below its page's or group's top edge it stands. | a signed absolute Length, in the parent's coordinates, as every object's; 0in when omitted | `0in` | — | no |
| `width` | The width of the frame; without one it is as wide as its text. | a positive absolute Length; omitted on a rectangular frame holding its own text, derived from its text (auto-size) | its text's widest line | — | no |
| `height` | The height of the frame; without one it grows with its text. | a positive absolute Length; omitted on a rectangular frame holding its own text or ending its story's route, derived from its text (auto-size) | its text's height | — | no |
| `inset` | The space between the frame's edges and its text. | a nonnegative absolute Length the frame can hold, or a record of top, right, bottom and left merging with its style's | `0in` | — | its object style: its `style:` chain, then `for:` styles |
| `gutter` | The space between two columns. | a nonnegative absolute Length; also on an object style | `4mm` | — | its object style: its `style:` chain, then `for:` styles |
| `columns` | How many columns the text runs in. | a whole number, 1 or more; also on an object style | `1` | — | its object style: its `style:` chain, then `for:` styles |
| `column-balance` | Ends the last columns of the text at the same height. | a Boolean; false when omitted; true sets its columns to an even height when it holds its text's last line | `false` | — | no |
| `vertical-align` | Whether the text stands at the frame's top, middle or foot, or fills its height. | top, center, bottom or justify: where its composed text stands in its box, its lines moved down together by the least room its columns leave (center half of it) or spread down to its foot (justify); top when omitted; not with along, and only top with shape | `top` | — | no |
| `grow` | Whether a frame without a height grows down or up with its text. | down or up: with no height written, `y` is its top edge (down) or its bottom edge (up) as it grows with its text; down when omitted; not with shape, along, area or height | `down` | — | no |
| `first-baseline` | How far below the frame's top the first line of text stands. | ascent, cap-height, x-height, leading or an absolute Length of zero or more: how far below its top inset each column's first baseline stands: the body text's leading above the baseline or its line's faces' ascent, the larger, its own extra leading dropped; its face's cap height or x-height, its line's leading, or that length; ascent when omitted; not with along, and only ascent with shape | `ascent` | — | no |
| `column-rule` | A line between the columns. | a line: a paint, a `\let` line's name or a record of `paint`, `width`, `dash` and `cap`, black and 1pt where not written, or none; drawn down the middle of each gutter, from its inset box's top to its bottom, after its own paint and before its text | `none` | — | no |
| `fill` | The paint behind the frame's text. | a paint: a colour, a tint, a gradient or none; none when omitted; painted in its box behind its text | `none` | — | its object style: its `style:` chain, then `for:` styles |
| `stroke` | The line round the frame, or along the edges it names. | a box's line, as a rectangle's: a paint, a `\let` line's name, or a record of `paint`, `width`, `dash`, `cap`, `join` and `position`, or a record of its edges, in place or named with `\let`; none when omitted; over its fill, behind its text | `none` | — | its object style: its `style:` chain, then `for:` styles |
| `corner` | How far the frame's corners are rounded. | one radius, as a rectangle's corner, or a record of its corners; square when omitted | `0pt` | — | its object style: its `style:` chain, then `for:` styles |
| `layer` | The document layer it is painted on. | a declared layer's name, on an object directly on its page and on a paginate's text (LANGUAGE "Layers and output"); also on `\image`, `\group`, `\rectangle`, `\ellipse`, `\line`, `\path`, `\union`, `\intersect`, `\subtract`, a declared outline, an artwork's use, `\paginate` | the document's `default-layer` | — | no |
| `style` | An object style to start from; the options written here go before it. | a declared style's name: its object options, below the object's own; also on `\image`, `\group`, `\rectangle`, `\ellipse`, `\line`, `\path`, `\union`, `\intersect`, `\subtract`, a declared outline, an artwork's use | its `for:` styles | — | no |
<!-- options:end -->

A frame receives text, a story's routed through it or its own body's, on a page, in a group or in
an artwork; it is a rectangle, an outline (`shape:`) or a path (`along:`).

```litryn
\page(harbour, size: a5){
  \frame(lead, x: 18mm, y: 18mm, width: 112mm, height: 60mm, columns: 2, gutter: 5mm,
         fill: sand, vertical-align: center){The harbour opens to the north …}
  \frame(note, x: 18mm, y: 204mm, width: 112mm, grow: up){A frame as tall as its text.}
}
```

#### Exact behaviour

- Its `fill`, `stroke` and `corner` paint its box behind its text and reach nothing of the text
  ([PUBLISHING](PUBLISHING.md#a-frames-own-paint)). An `inset` is one length for
  every edge or a record of some, `inset: (top: 5mm, left: 3mm)`: an edge it leaves out is the
  style's, else 0. In a shaped frame each edge's inset keeps lines from the outline on that side.
- `gutter` is 4mm unless written, as a `\paginate`'s is; it is read where the frame has more than
  one column, and a margin note stands one from its frame's columns.
- Its `style:` is its object style and passes no text property to its text ([\style](#style));
  `text-style:` names the style its own text starts in, as on a story and a paginate.
- **Text in one frame**: `\frame(x: …, y: …){text}` is a story of its own routed through that
  frame, with no `\story` and no id needed. A frame with a body cannot be in a `through:` route.

##### Shaped frames

```litryn
\frame(pond, x: 18mm, y: 18mm, shape: \ellipse(width: 112mm, height: 90mm), inset: 3mm){…}
```

`x` and `y` place the outline's own origin, and the frame's box is the outline's bounds. `columns`
and `gutter` cut the box as a rectangle's; a line's room in its column is what lies inside the
outline across the line's whole height, less `inset` at each end, and a page's wrap cuts it further.
A stretch has room for a line as [beside a wrap](#text-wrap); where a notch leaves two, the line
runs from the left one into the right. A line with no room goes down to the next sixty-fourth of an
inch from the column's top, or to the next column. `fill` and `stroke` paint the outline; a rounded
outline is the shape's own (`\rectangle(corner:)`). In a group the group's transform applies once
and a page's wraps reach the frame in its coordinates; in an artwork each use's frame takes the
outline its instance reads. A frame in an artwork or in a `\group` set in text takes
`inset` as any frame does and, a rectangular one, `vertical-align`; it has no `columns` or `gutter`.

##### Text on a path

```litryn
\let(arc: \path{\move(x: 0mm, y: 40mm) \to(x: 112mm, y: 40mm, via: (x: 56mm, y: 0mm))})
\page(harbour, size: a5){
  \frame(arch, x: 18mm, y: 22mm, along: arc){Welcome to the old harbour}
  \frame(under, x: 18mm, y: 22mm, along: arc, path-side: bottom, path-end: 110mm){high water}
}
```

A closed path's text starts at its first point; `x` and `y` place the path's origin, and the
frame's box is its bounds. Its text is one line between `path-start` and `path-end`, read from the
start, or with `path-side: bottom` backwards from `path-end` on the other side. Each letter stands
at the middle of its advance on the line `path-align` names (of the line's largest face at its
size), as `path-effect` says (`gravity` toward the centre of the path's chords' ends, not its
control points); where the path runs straight up or down, `skew` and `ribbon` flatten a letter to
a line.

The next line goes to the next frame of the thread, and what no frame holds is overset. No
paragraph spacing or wrap applies; `stroke` draws the path. In a group or an artwork's use the
transform applies once. A paragraph box (open where it breaks across frames) and a strike,
underline or overline bend with the letters without a gap or an overlap; a link covers each letter
where it stands. The text is [edited in place](EDITOR_APP.md#pages-frames-and-objects).

##### Frame alignment

`vertical-align` moves a rectangular frame's composed lines down in its box, so it holds as many
lines as at the top and its thread runs on from the same place. `center` and `bottom` move the
lines of all its columns by half or all of the least room any column holding lines leaves above
its foot (inside its inset, above its footnotes), so the columns keep one top; `justify` spreads
each column's room evenly between its lines (a list's marker shares its item's line), a single
line staying at the top. Every frame of a thread aligns its own lines; a paginate's generated
frames align to the top. Lines that could not be set alike elsewhere are not moved: a frame that a
wrap reaches (without `wrap-ignore: true`), or that holds a line on the baseline grid, an object at
a column's top or bottom, a spanning paragraph or, justified, a table, a split paragraph or a drop
cap keeps its lines at the top, a problem (3165).

For `first-baseline`, `ascent` drops the line's own extra leading, as its `space-before` is
dropped: its baseline stands the larger of the body text's leading above the baseline (the
story's `leading`, else 1.2em, an em that of the document's font size, so every body page starts
alike, as TeX's `\topskip` does) and its faces' ascent (so tall type never crosses the inset) below
the top, never lower than its own leading puts it. A body paragraph is unchanged; a heading with
more leading rises; a line with less, such as a folio's, keeps its own. `cap-height` and `x-height`
are the face's its paragraph starts with, 0.7 and 0.5 of the size where the face gives none. The ink
may rise above the inset. It applies to the line at a column's top, or at the top of a band at the
frame's top, beside a wrap, in a shaped frame and below an object at a column's top alike (moved
down with it as it stood), not below a spanning paragraph, after a paragraph box's top inset or a
page break's kept space, on a path, nor to a table's, a split paragraph's, a note's or an object's
lines; on the baseline grid that line goes down to its grid line.

##### Auto-size frames

A rectangular frame that writes no `height`, holding its own text or last in its story's
`through:` route, is as tall as its text each time it composes, never written into source: its
lowest line's end below its column's top, its footnotes' room and its insets (an empty one is its
insets tall). Such a frame never oversets, and neither its page nor its bleed bounds it; one grown
past its page's bleed is warned of, since output trims it away. Everything else works as in any
frame (an aligned grown frame has no room left to move its lines). Columns that grow are not
implemented. <!-- refused 3176: \page(p, width: 4in, height: 4in){\frame(x: 0in, y: 0in, width: 2in, columns: 2){x}} --> A wrap below where the frame ends reaches nothing.

```litryn
\page(notice, size: a5){
  \frame(label, x: 20mm, y: 20mm, stroke: black, inset: 3mm){Read the file}
}
```

One holding its own text that writes no `width` is as wide as its widest line and its insets. A line
has the room from the frame's `x` to the right edge of the nearest group round it with a `width`,
else of its page, and breaks where that ends; in a group drawn in text it is the column the text
stands in, in an artwork the document's page, and past that edge the whole of it. There no
paragraph is justified: `justify` sets as `start`. A table, lanes, and a picture as wide as a share
of its text take all the room, so such a frame writes its width; so does one with a `column-rule`.
<!-- refused 3176: \page(p, width: 4in, height: 4in){\frame(x: 0in, y: 0in, column-rule: black){x}} -->
A frame of an artwork is as large as the largest text any use of the artwork shows in it.

##### Text wrap

```litryn
\page(harbour, size: a5){
  \frame(text, x: 18mm, y: 18mm, width: 112mm, height: 174mm, columns: 2, gutter: 6mm)
  \rectangle(x: 60mm, y: 40mm, width: 35mm, height: 30mm, fill: sand, wrap: bounds,
             wrap-gap: 3mm)
}
```

Every drawn shape and drawn outline, `\image`, `\group` and use of an artwork on a page, directly
or in groups, takes `wrap`, `wrap-gap` and `wrap-side`. The text of every frame on its page whose
columns it meets goes around it, whatever the paint order, unless the frame has
`wrap-ignore: true`, stands inside the wrapping group or is the wrapping use's own text. No wrap
reaches a header or footer, which stands where its page puts it. Wraps add up, and text follows a
moved object.

**Its box.** `bounds` is the object's box (an image's size, a line's ends, a path's or outline's end
points and curve extremes) through its groups' transforms, upright, grown by its gap; a stroke
beyond the box does not count, and a line along an axis with no gap blocks nothing. A group's or
use's box holds what it shows there. Under a group that clips, it is the part that shows, each clip
taken in its group's coordinates (outside its `fit`) and then upright, so under a turned clip a
little more than shows; an object its clips hide entirely wraps nothing. A mask does not narrow it.

**Lines beside it.** A line meets a wrap where their heights overlap. What the wraps meeting it
leave of its column are its stretches, left to right. One has no room for the line where it is
narrower than a quarter of the column, or than the line's first word, up to where that may first
break, with the line's indents. `bounds` keeps the text on its `wrap-side`: `both` sides when
omitted, `largest` the wider one (left on a tie), `left`, `right`, or `inside` and `outside` [by the
page](#inside-outside); `jump` keeps every line off it, the text going on below; `jump-column` ends
its column at its top. A line no stretch has room for goes down to where the first of the wraps
meeting it ends, or to the next column past a `jump-column` one. With one, it is set there at its
width less its indents. With more, it is set in the first and opens a row: the paragraph's next
lines take the row's next stretches with room for them in turn at the row's baseline, while no
taller above or below it than the opening line, then the text goes on below the row. A row ends with
its paragraph. A word wider than its whole column is set where no wrap narrows it, and a line that
nothing in a column has room for, met at the column's top, in the first stretch there: both run past
their space, with a warning. Where no column from there on leaves a line any stretch, as under an
object that covers every page's column, the text stands as if nothing stood there (3091). A
paragraph is first broken into lines as if its first line's column
went on for ever with nothing in it; it keeps those lines where they meet no wrap and no column of
another width.

**In an artwork** a wrap reaches every page a use or a decoration places the artwork, as what it
shows there through the use and within the clips above it, and every frame on that page, the
artwork's own included, except one inside the wrapping group; a nested use's wrap is its artwork's
box through both uses. An artwork used only as a mask wraps nothing. A decoration written as a call
takes the wrap options too, `[\tide(wrap: bounds, wrap-gap: 3mm)]`, on every page its
`decorations:` key gives it, generated pages included, never its own text.

**`wrap: outline`** follows the outline of a `\rectangle` (its corners too), `\ellipse`, `\path`,
drawn outline or boolean, or of a `\group` of these, in a page's tree under no clip or mask: the
geometry as the boolean operations flatten it
([PUBLISHING](PUBLISHING.md#geometry-values-and-clipping)), not its stroke, through its groups'
transforms. Across each line's band, grown by the top and bottom gap, it blocks the outline's extent
there, grown by the side gaps, and out to the column's edge on a side it keeps the text from
(`largest` chosen once, by the object's whole extent in the column). A line with no room steps down
by sixty-fourths of an inch, so lines lengthen as the outline narrows (`examples/text-wrap.litryn`).
Each column reads only the outlines reaching it. An image's outline is its rectangle or, for a PNG
with transparency (alpha or `tRNS`), follows its alpha channel: each pixel row from its first
visible pixel to its last, rounded outward. A group's outline joins its images' and its shapes'.

**Objects in text.** An object anchored off its line ([Anchored objects](#anchored-objects))
takes no room in its text: its line shares the place of its anchor line and goes where that line
goes (a break written between them comes before both, and a heading before it keeps with that
line), and the text of its frame and of every frame on its page whose columns its box meets goes
around it, unless the frame has
`wrap-ignore: true`. Across, it stands at its column's start, centre or end by its `align`; down,
`above` stands its top gap below where the text before it ends in its column (the column's top
when none does), below any other wrapping object `above` a line there, written before it, that it
would cover, that one's bottom gap apart, and `top` and `bottom` at the column's top or foot, beyond the wrapping objects
there written before it, each its gap apart. A margin note and a free object stand where they would
without a wrap.
The column is its anchor line's; `x` and `y` move its wrap with its paint. One written last in its
text or its table cell, with no line after it, stands in: it takes its own line, its wrap moving no
text.

Such objects are placed as they are written, each where its line stands in the text set around those
before it. The text is then set around it too, and it stays where it was placed, even where its own
wrap or a later one's sends its line on to the next column or page. One at a column's top or foot is
placed before the others of its column: those by lines it moves are placed again with it there. One
`above` its line that would pass its column's foot goes on to the next column with that line. An
object whose wrap reaches another text stands where its own text placed it, and both texts are
composed again around it, until no other such object is found; after four compositions the fourth is
kept, with a warning.

**Footnotes beside a wrap** are set as anywhere else: a column's note area stands at its foot and
takes no wrap. A wrap reaching into it is a problem at the notes, which the object then stands
over; the text above goes around it as anywhere. An object at a column's top or bottom beside a
wrap moves its column's lines only where no wrap meets a moved line, where it was set, where it
moves to or between.

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| A shaped frame written wrongly | 3134 | `width`, `height`, `area`, `corner`, `column-balance` or a stroke by edge with `shape`; a shape that is no geometry, or empty |
| Text on a path written wrongly | 3135 | an area option (`width`, `height`, `inset`, `gutter`, `columns`, `area`, `corner`, `column-balance`, `vertical-align`, `first-baseline`) or `shape` with `along`; a path option without it; an `along` that is no geometry, empty or of two subpaths; `path-start` or `path-end` past the path or out of order; a path word its row lacks |
| Not plain paragraphs | 3122 | in a shaped frame or on a path: footnotes (at the first mark), tables, lists, split or spanning paragraphs, the baseline grid, drop caps, first-line styles; beside a wrap: tables, split or spanning paragraphs, the baseline grid; at that text: a shaped frame then takes its text as the box round its shape does, a path's text stands in the page's width from the path's box down, and a wrap moves none of it |
| `vertical-align` that cannot move its lines | 3165 | another word; other than `top` with `shape`, with a wrap reaching a column, on the baseline grid, with an object at a column's top or bottom or a spanning paragraph's line; `justify` also beside a table's, a split paragraph's or a drop cap's line (`wrap-ignore: true` lets a frame align beside a wrap) |
| `first-baseline` that cannot place its line | 3166 | another word or a negative length; other than `ascent` with `shape`, in a story a wrap reaches, or with an object at a column's top or bottom |
| An auto-size frame written wrongly | 3176 | at the option: `grow` with `shape`, `along`, `area` or `height`, or another word; at the frame: an omitted height on a frame its story runs on from; an omitted `width` on a frame that holds no text of its own, or with a `column-rule`; not implemented: more than one column, `column-balance`; a wrap reaching its column or an object at its column's bottom, at `grow` or else the frame <!-- refused 3176: \page(p, width: 4in, height: 4in){\frame(x: 0in, y: 0in, column-rule: black){x}} --> |
| A frame grown past its page's bleed (warning) | 4006 | |
| A wrap written wrongly | 3119 | a word its row lacks, a `wrap-gap` below zero, `wrap-gap` or `wrap-side` without `wrap` |
| A wrap of a geometry (not implemented) | 3121 | <!-- refused 3121: \page(p, width: 4in, height: 4in){\rectangle(x: 0in, y: 0in, width: 1in, height: 1in, wrap: \ellipse(width: 1in, height: 1in))} --> |
| `wrap: outline` it cannot follow (not implemented) | 3158 | a PDF's or SVG's drawing, a line, an artwork's use, a decoration, an object written in text, under or holding a clip or a mask, inside an artwork <!-- refused 3158: \page(p, width: 4in, height: 4in){\line(x: 0in, y: 0in, to: (x: 1in, y: 1in), wrap: outline)} --> |
| A wrap on an object in its line | 3308 | |
| A wrap on an object that a group in its line or a figure holds | 3120 | at the wrap |
| A wrap on a figure or a table | 3351 | |
| A wrapping object last in its text or its table cell | 3352 | it stands in |
| Texts whose objects reach each other not settled (warning) | 4061 | after four compositions, at the first wrap still found to reach another text |
| A wrap reaching into the footnotes | 3159 | at the text of the note area's first line |
| A top or bottom object moving wrapped lines | 3160 | at the object |
| A list, drop cap, first line's style or balancing columns beside a wrap | 3161 to 3164 | in that order: at the first item's text or empty braces, the paragraph, the paragraph, the story's first paragraph |

### \image

| Command | Options | Meaning |
| --- | --- | --- |
| `\image` | subject `file`, `id, pdf-page, pdf-box, sha256, width` or `height, alt, x, y, anchor, align, span, layer`, wrap options, `style` | Placed art (PNG, JPEG, TIFF, PDF, SVG; PSD and AI not implemented) at its natural size or scaled. <!-- refused 3021: \page(p, width: 4in, height: 4in){\image("a.psd", x: 0in, y: 0in)} --> |

<!-- options: image -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `alt` | What the picture shows, for readers who cannot see it; empty text marks decoration. | a literal String describing this placement on a page or in text. A page description cannot contain U+0000. An empty string marks decoration. A page image with no description is an artifact in tagged PDF. An image in a group in text describes the group, unless the group has an `alt` of its own. An image inside an artwork definition takes no description | absent | — | no |
| `file` | The picture to place, a file of the project. | a String, the subject: a relative project path ending in .png, .jpg, .jpeg, .tif, .tiff, .pdf or .svg, leaving neither the project nor a link | required | the project | no |
| `sha256` | The file's checksum, so that a changed file is noticed instead of used. | a String of 64 lowercase hexadecimal digits, checked against the bytes of its file | unpinned: the bytes the file holds | — | no |
| `pdf-page` | Which page of the PDF to show. | a whole Number from 1: the page of a PDF the image shows, at most its page count; on a PDF only | `1` | — | no |
| `pdf-box` | Which of the PDF page's boxes to show. | the Symbol `crop`, `art`, `trim`, `bleed` or `media`: the page's box the image shows, within its media box; on a PDF only; an absent art, trim or bleed box is the crop box, an absent crop box the media box | `crop` | — | no |
| `x` | How far right of its page's or group's left edge it stands. | a signed absolute Length, in the parent's coordinates; 0in when omitted | `0in` | — | no |
| `y` | How far below its page's or group's top edge it stands. | a signed absolute Length, in the parent's coordinates; 0in when omitted | `0in` | — | no |
| `width` | Scales the picture to this width; its height follows. | a positive absolute Length scaling the natural size in proportion; in text also a percentage above 0 and at most 100% of the measure of its text; not with `height` | its file's natural size: its pixels at their stored ppi, 72 without one | — | no |
| `height` | Scales the picture to this height; its width follows. | a positive absolute Length scaling the natural size in proportion; not with `width` | its file's natural size: its pixels at their stored ppi, 72 without one | — | no |
| `anchor` | Where an object written in text stands: in its line, above it, or in the margin. | inline, above, top, bottom, outside, inside or free: where an object written in text stands (LANGUAGE "Anchored objects"); inline when omitted; also on `\group`, `\rectangle`, `\ellipse`, `\line`, `\path`, an artwork's use | `inline` | — | no |
| `id` | A name for it, by which the rest of the document refers to it. | a Symbol, on an object of a page's, an artwork's or a group's body; also on an artwork's use, a declared outline | no id | — | no |
| `align` | Where an object written in text stands across its column. | `start`, `center`, `end`, `left`, `right`, `outside` or `inside`: where an object written in text stands across its column, off its line (LANGUAGE "Anchored objects"); also on `\group`, `\rectangle`, `\ellipse`, `\line`, `\path`, an artwork's use | `center` | — | the nearest element round it that says a place |
| `span` | How many of its frame's columns an object written in text reaches across. | `none`, `all` of its frame's columns or 2 or more of them from the first: how far an object written in text reaches, off its line; also on `\group`, `\rectangle`, `\ellipse`, `\line`, `\path`, an artwork's use | `none` | — | no |
<!-- options:end -->

`\image` places a picture from a project file at its natural size or scaled in proportion; vector
art stays vector.

```litryn
\page(cover, size: a5){
  \image("images/river.jpg", x: 18mm, y: 18mm, width: 112mm)
  \image("leaflet.pdf", x: 18mm, y: 120mm, pdf-page: 2, pdf-box: trim)
}
```

#### Exact behaviour

**Placed pictures size alike.** An `\image` and a use of an artwork, wherever placed, stand at
their natural size (an image's from its file, a use's the far corner, from its origin, of what its
artwork draws with its inputs); `width` or `height` scales it in proportion about its origin, an
image in text also to [a share of its column](#anchored-objects). A
box to fit a picture to, a crop and a stretch are its `\group`'s; an image has no `fit`, `clip` or
adjustment (a brighter photo is a new file). A decoration takes no size, a visual command's call
takes its Lua's arguments alone, and a drawn shape or outline is sized by its own geometry.

##### Image files

The subject locates a project file by `\use`'s rule; its bytes must be the format its extension
names. The digest of its bytes is its identity: replacing the file changes what paints, and images
naming one path share its bytes. `sha256:` verifies: other bytes at the path, or a second image
pinning the path to other bytes, are a problem at that image. A missing file and a changed pin
stand in ([Problems and their stand-ins](#problems-and-their-stand-ins)); nothing searches for a
file elsewhere.

A PNG, JPEG or TIFF paints its pixels at their stored resolution, 72 ppi without one, turned or
mirrored by its EXIF orientation (a quarter turn swapping its natural width and height), in the
colours its file states, as browsers show them; PDF output keeps a TIFF's samples at their depth,
a CMYK file's as its inks. An image has no fixed size limit.
[PUBLISHING](PUBLISHING.md#immutable-image-paint) gives which forms of each format read.

A PDF places one page whole, its natural size the `pdf-box` after the page's own rotation; it must
embed its fonts, and the preview, which renders no PDF, draws its box with the file's name and
page. An SVG is read into Litryn's own paint, its text set in the document's declared faces
([OUTPUT](OUTPUT.md#placed-svg-drawings) lists what it draws); its natural size is its `width` and
`height` in absolute units (a unit-less number is a CSS pixel, 1/96 inch), a missing one following
its `viewBox`.

#### Refusals

Each is at the image naming the file, unless the table says otherwise.

| Problem | Code | When |
| --- | --- | --- |
| Both `width` and `height` | 3013 | at the one written second |
| A length on a use with no natural size | 3310 | its artwork draws nothing right of and below its origin |
| A file that does not read | 3064, 3215, 3216, 3217 | in that order: its header; cut short; damaged data; more memory to decode than the computer could give |
| A JPEG coded otherwise | 3092 | |
| Colours that cannot be used | 3093, 3218, 3220 | in that order: an unusable ICC profile; a zero `gAMA` or a `cHRM` making no colours; a PNG's `cICP` chunk |
| An animated PNG | 3219 | |
| A TIFF it does not read | 3221 to 3223 | in that order: JPEG data; another compression (CCITT fax, LZMA, Zstandard, WebP, old LZW); another form (palette, bilevel, floating-point, YCbCr, Lab, BigTIFF) |
| A PDF it does not place | 3097 to 3105 | in that order: damaged; encrypted; a filter it does not decode; annotations; optional content; a font not embedded; a page past the document's; past the reader's bounds; a version after 1.7, a user unit, a rotation not a multiple of 90 or a stream in another file |
| A pin's form | 3414 | a `sha256:` that is not 64 hexadecimal digits `0` to `9` and `a` to `f` |
| `pdf-page` or `pdf-box` written otherwise | 3106 | or on a file that is no PDF, at the option |
| An SVG it does not place | 3108 to 3118 | in that order: its XML or SVG does not read; scripts or event attributes; a reference outside the file; `image` or `foreignObject`; filters or masks; style sheets; animation; text the document cannot set; what is not drawn; no size; past the reader's bounds |

### \rectangle

| Command | Options | Meaning |
| --- | --- | --- |
| `\rectangle` | subject `id`, `x, y`, `width, height` (required) or `area`, `corner, fill, stroke, overprint, anchor, align, span, layer`, wrap options, `style` | Draws a rectangle; as a value, its outline. |

<!-- options: rectangle, ellipse, rectangle value -->
| Context | Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- | --- |
| rectangle | `area` | Gives it the place and size of a part of its page, such as `bleed`. | page, bleed, margins, header or footer: that box of its page, instead of x, y, width and height; also on `\ellipse` | its box from x, y, width and height | — | no |
| rectangle | `x` | How far right of its page's or group's left edge it stands. | a signed absolute Length, in the parent's coordinates; 0in when omitted; also on `\ellipse`, `\line` | `0in` | — | no |
| rectangle | `y` | How far below its page's or group's top edge it stands. | a signed absolute Length, in the parent's coordinates; 0in when omitted; also on `\ellipse`, `\line` | `0in` | — | no |
| rectangle | `width` | How wide it is. | a positive absolute Length, with `height`; also on `\ellipse` | required, with `height`, unless `area` is written | — | no |
| rectangle | `height` | How tall it is. | a positive absolute Length, with `width`; also on `\ellipse` | required, with `width`, unless `area` is written | — | no |
| rectangle | `corner` | How far its corners are rounded. | a nonnegative absolute Length for every corner, or a record of `top-left`, `top-right`, `bottom-right` and `bottom-left`, each at most once, merging by part with zero; each radius at most half the shorter side where drawn; square when omitted; the record in place or named with `\let`; also on a rectangle value | `0pt` | — | its object style: its `style:` chain, then `for:` styles |
| rectangle | `corner.top-left` | How far the top left corner is rounded. | a nonnegative absolute Length; also on `\frame`, a rectangle value, an object style, a paragraph box, `\table`, `\cell` | `0pt` | — | no |
| rectangle | `corner.top-right` | How far the top right corner is rounded. | a nonnegative absolute Length; also on `\frame`, a rectangle value, an object style, a paragraph box, `\table`, `\cell` | `0pt` | — | no |
| rectangle | `corner.bottom-right` | How far the bottom right corner is rounded. | a nonnegative absolute Length; also on `\frame`, a rectangle value, an object style, a paragraph box, `\table`, `\cell` | `0pt` | — | no |
| rectangle | `corner.bottom-left` | How far the bottom left corner is rounded. | a nonnegative absolute Length; also on `\frame`, a rectangle value, an object style, a paragraph box, `\table`, `\cell` | `0pt` | — | no |
| rectangle | `fill` | The paint inside it. | a paint: a colour (sRGB, CMYK, grey, Lab or a spot ink), a tint, a gradient in one colour space, or none; none when omitted; also on `\ellipse`, `\path`, `\union`, `\intersect`, `\subtract`, a declared outline | `none` | — | its object style: its `style:` chain, then `for:` styles |
| rectangle | `wrap` | How the text of nearby frames goes round it. | none, bounds, outline, jump or jump-column: how text in a frame on its page goes around it; none when omitted; on a page or in an artwork, in groups too, and on a decoration, around what shows of it; outline follows a drawn shape's outline, or a group's shapes', in a page's tree under no clip or mask; also on `\ellipse`, `\path`, `\union`, `\intersect`, `\subtract`, `\group`, `\image`, a declared outline | `none` | — | its object style: its `style:` chain, then `for:` styles |
| rectangle | `wrap-gap` | The space kept free between it and the text going round it. | Insets, none below zero, by top, bottom, and left and right or inside and outside (LANGUAGE "Inside and outside"): the space kept around its wrap; with wrap; also on `\ellipse`, `\line`, `\path`, `\union`, `\intersect`, `\subtract`, `\group`, `\image`, a declared outline, an artwork's use | `0pt` | — | its object style: its `style:` chain, then `for:` styles |
| rectangle | `wrap-side` | On which sides of it the text runs. | both, largest, left, right, inside or outside (LANGUAGE "Inside and outside"): the side the text takes, both for text on both sides, each line running on from the left into the right; both when omitted; with wrap; also on `\ellipse`, `\line`, `\path`, `\union`, `\intersect`, `\subtract`, `\group`, `\image`, a declared outline, an artwork's use | `both` | — | its object style: its `style:` chain, then `for:` styles |
| rectangle | `overprint` | Which of its paints print over what lies under them instead of replacing it. | none, fill, stroke or both: which paints print over what is under them; none when omitted; also on `\ellipse`, `\path`, `\union`, `\intersect`, `\subtract`, a declared outline | `none` | — | its object style: its `style:` chain, then `for:` styles |
| rectangle | `stroke` | The line round it, or along the edges it names. | a line: a paint (a colour, a tint, a gradient spanning the box the line paints, or none), a `\let` line's name, or a record of `paint`, `width`, `dash` (a positive length or a list of them, on and off; `[]` is solid), `cap`, `join` and `position`, merging by part with the default line (1pt, black, solid, butt, miter, center); the default line when omitted, none beside a fill that paints; or a record of its edges, `top`, `right`, `bottom` and `left`, each at most once and never beside a line's part, each a line, in place or named with `\let`, running along rounded corners' arcs | the default line, 1pt black; none beside a fill that paints | — | its object style: its `style:` chain, then `for:` styles |
| ellipse | `stroke` | The line along its outline. | a line, as a rectangle's: a paint, a `\let` line's name, or a record of `paint`, `width`, `dash`, `cap`, `join` and `position`, but none of edges; the default line when omitted, none beside a fill that paints; also on `\union`, `\intersect`, `\subtract` | the default line, 1pt black; none beside a fill that paints | — | its object style: its `style:` chain, then `for:` styles |
| rectangle | `stroke.top` | The line along the top edge. | a box's line: a paint (a gradient spanning what the line stroking the whole box would), a `\let` line's name, or a record of `paint`, `width`, `dash`, `cap`, `join` and `position`, merging by part with the default line; not stroked when omitted; also on `\frame`, a paragraph box, `\table`, `\row`, `\cell` | `none` | — | no |
| rectangle | `stroke.right` | The line along the right edge. | a box's line: a paint (a gradient spanning what the line stroking the whole box would), a `\let` line's name, or a record of `paint`, `width`, `dash`, `cap`, `join` and `position`, merging by part with the default line; not stroked when omitted; also on `\frame`, a paragraph box, `\table`, `\row`, `\cell` | `none` | — | no |
| rectangle | `stroke.bottom` | The line along the bottom edge. | a box's line: a paint (a gradient spanning what the line stroking the whole box would), a `\let` line's name, or a record of `paint`, `width`, `dash`, `cap`, `join` and `position`, merging by part with the default line; not stroked when omitted; also on `\frame`, a paragraph box, `\table`, `\row`, `\cell` | `none` | — | no |
| rectangle | `stroke.left` | The line along the left edge. | a box's line: a paint (a gradient spanning what the line stroking the whole box would), a `\let` line's name, or a record of `paint`, `width`, `dash`, `cap`, `join` and `position`, merging by part with the default line; not stroked when omitted; also on `\frame`, a paragraph box, `\table`, `\row`, `\cell` | `none` | — | no |
| rectangle value | `x` | How far right the outline is moved. | a signed absolute Length offsetting the outline in its own coordinates; 0in when omitted; also on an ellipse value, a path value, a boolean value | `0in` | — | no |
| rectangle value | `y` | How far down the outline is moved. | a signed absolute Length offsetting the outline in its own coordinates; 0in when omitted; also on an ellipse value, a path value, a boolean value | `0in` | — | no |
| rectangle value | `width` | How wide the outline is. | a positive absolute Length; required; also on an ellipse value | required | — | no |
| rectangle value | `height` | How tall the outline is. | a positive absolute Length; required; also on an ellipse value | required | — | no |
| rectangle value | `fill` | An outline used as a value paints nothing; its fill is set where it is drawn. | no paint: an outline paints nothing; `fill`, `stroke` and `layer` belong where it is drawn; also on an ellipse value, a path value, a boolean value | none: an outline paints nothing | — | no |
<!-- options:end -->

`\rectangle` draws a rectangle, its corners square or rounded; written where a value is expected,
it is an outline.

```litryn
\page(cover){
  \rectangle(area: bleed, fill: \tint(rust, amount: 20%))
  \rectangle(x: 18mm, y: 18mm, width: 40mm, height: 25mm, corner: 2mm, fill: sand,
             stroke: (paint: rust, width: 0.5pt, dash: [3pt, 2pt]))
}
```

#### Exact behaviour

- Its paint follows [Paint](#5-visual-composition); `stroke` may be a record of its edges, each a
  line, running along rounded corners' arcs.
- [PUBLISHING](PUBLISHING.md#drawn-shapes) gives how corners, edges, aligned strokes and dashes
  are drawn.

#### Refusals

These hold for every drawn shape.

| Problem | Code | When |
| --- | --- | --- |
| A size or `to:` missing | 3014 | a rectangle or an ellipse without `width` and `height` or `area`, a line without `to:` |
| A line written wrongly | 3067 | a part the shape does not take, an unknown or repeated part, or a wrong value, at that part |
| A stroke inside or outside an open outline | 3068 | an unfilled path's, or an outline with an open part |
| A corner written wrongly | 3070 | a negative radius, a plain number, an unknown, repeated or unnamed corner |
| An edge record written wrongly | 3071 | an edge twice, or beside a line's part |

### \ellipse

| Command | Options | Meaning |
| --- | --- | --- |
| `\ellipse` | subject `id`, `x, y`, `width, height` (required) or `area`, `fill, stroke, overprint, anchor, align, span, layer`, wrap options, `style` | Draws an ellipse; as a value, its outline. |

`\ellipse` draws the ellipse filling its box; written where a value is expected, it is an outline.
It takes a [rectangle's](#rectangle) options but `corner`, and a stroke of one line.

```litryn
\ellipse(x: 30mm, y: 40mm, width: 20mm, height: 12mm, fill: sand, stroke: rust)
```

### \line

| Command | Options | Meaning |
| --- | --- | --- |
| `\line` | `x, y` or `from`, `to` (required), `stroke` (black; arrowheads `stroke.start`, `stroke.end`), `route, turn-at, corner, label-at, label-side, label-style, overprint, anchor, align, span, layer`, wrap options, `style` | Draws a line, straight or with right angles, also from one object to another; its body is its label. |

<!-- options: line -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `wrap` | How the text of nearby frames goes round it. | none, bounds, jump or jump-column: how text in a frame on its page goes around its box; none when omitted; on a page or in an artwork, in groups too, and on a decoration, around what shows of it; also on an artwork's use | `none` | — | its object style: its `style:` chain, then `for:` styles |
| `stroke` | The line it is drawn with: its paint, width, dashes and ends. | a line, as a rectangle's: a paint, a `\let` line's name, or a record of `paint`, `width`, `dash`, `cap`, `join`, `start` and `end`; the default line when omitted | the default line, 1pt black | — | its object style: its `style:` chain, then `for:` styles |
| `from` | The object the line starts at, or a point of it, such as `box.right`. | the name of an object that stands with the line, on its page, in its artwork or in its drawing: the line starts at that object's edge, on the way to its middle; or a point of its box, such as `box.left`, by the words of `content-align`; in place of `x` and `y` | the line's x and y | — | no |
| `to.x` | How far right of the line's start its end is. | a signed absolute Length, in the line's own coordinates, whose origin is its start | required | — | no |
| `to.y` | How far below the line's start its end is. | a signed absolute Length, in the line's own coordinates, whose origin is its start | required | — | no |
| `overprint` | Whether the line prints over what lies under it instead of replacing it. | none, stroke or both: whether the line prints over what is under it, `both` as `stroke`; none when omitted | `none` | — | its object style: its `style:` chain, then `for:` styles |
| `to` | Where the line ends: a point, or an object or a point of it. | a record of `x` and `y`: the line's end, in its own coordinates, whose origin is its start; or the name of an object, or a point of one, as `from` takes | required | — | no |
| `route` | Whether the line goes straight or with right angles. | straight or elbow: elbow draws level and upright pieces only; straight when omitted | `straight` | — | its object style: its `style:` chain, then `for:` styles |
| `turn-at` | How far from its start a line with right angles first turns. | a positive absolute Length along its first piece; ignored on a straight line, and where the line would need a turn more | the middle of the gap it crosses | — | its object style: its `style:` chain, then `for:` styles |
| `corner` | How far the turns of a line with right angles are rounded. | a nonnegative absolute Length, the radius of every turn, less where a piece is too short for it; ignored on a straight line | `0pt` | — | its object style: its `style:` chain, then `for:` styles |
| `label-at` | How far along the line its label stands. | a nonnegative absolute Length from the line's start, or a Ratio of the line from 0% to 100%; ignored without a label | the middle of its longest piece | the line's length | its object style: its `style:` chain, then `for:` styles |
| `label-side` | Which side of the line its label stands on. | top, bottom, left, right or center; center is on the line, which stops on both sides of the label; ignored without a label | above a level piece, right of an upright one | — | its object style: its `style:` chain, then `for:` styles |
| `label-style` | The style that the line's label is set in. | a declared style's name, its text and paragraph properties; ignored without a label | the document's text | — | its object style: its `style:` chain, then `for:` styles |
<!-- options:end -->

`\line` draws a line from its `x` and `y` to `to`, or from one named object to another: straight,
or with right angles.

```litryn
\line(x: 18mm, y: 30mm, to: (x: 112mm, y: 0mm), stroke: (width: 0.5pt, end: arrow))
```

#### Exact behaviour

A record in `to` is in the line's own coordinates, whose origin is its start. Its stroke takes
every line part but `position`; it has no `fill` or `area`.

#### Lines between objects

`from:` and `to:` take the name of an object: a `\frame`, a drawn shape, an `\image`, a `\group`
or an artwork's use. The line goes where the object goes.

```litryn
\style(arrow, stroke: (end: arrow))
\page(chart, width: 160mm, height: 60mm){
  \group(x: 10mm, y: 10mm, arrange: row, gap: 15mm){
    \frame(read, width: 30mm, height: 12mm, stroke: black){Read the file}
    \frame(check, width: 30mm, height: 12mm, stroke: black){Check it}
    \ellipse(done, width: 20mm, height: 12mm)
    \line(from: read, to: check, style: arrow)
    \line(from: check, to: done, style: arrow)
  }
}
```

- **A name**, `read`: the line aims at the middle of the object's box and stops at the object's
  edge on the way there, on an ellipse, a rounded corner or a path as well.
- **A point of its box**, `read.right`: `left`, `right`, `top`, `bottom`, `center`, `top-left`,
  `top-right`, `bottom-left` or `bottom-right`.
- **A record**, only in `to:`, `(x: 20mm, y: 0mm)`: measured from the line's start.

`from:` stands in place of `x` and `y`. An arrowhead's tip ends at the outside of the object's own
line; a line's end without one runs through it, to the outline itself. Where two objects lie over
one another, a line between their edges has no way to go, and it joins their middles instead.

The line and what it names stand together: on one page, in one artwork or in one `\group` set in
text, however deep in groups, also turned and scaled ones. In an arranged group such a line takes
no cell, and the cells don't make room for it. A drawing set in text or in a figure does: it is as
large as all it shows, on every side. The line takes no `wrap`. It is left out, with a problem at
the option, when nothing of that name stands with it or shows anything.

#### Lines with right angles

`route: elbow` draws a line of level and upright pieces. In a style it serves a whole flow chart:

```litryn
\style(arrow, route: elbow, stroke: (end: arrow))
\page(chart, width: 160mm, height: 60mm){
  \group(x: 10mm, y: 10mm, arrange: column, gap: 1.5cm){
    \frame(found, inset: 3mm, stroke: black){File found?}
    \group(arrange: row, gap: 1cm){
      \frame(save, inset: 3mm, stroke: black){Save it}
      \frame(stop, inset: 3mm, stroke: black){Stop}
    }
    \line(from: found, to: save, style: arrow)
    \line(from: found, to: stop, style: arrow)
  }
}
```

Between two objects the line follows how they are arranged, not how far apart they are. What counts
is the nearest group with an `arrange` that holds both:

- **In a row** it goes from a right side to a left one, or back; **in a column** from a bottom to a
  top, or back. It turns in the middle of the first gap it comes to, so the lines from one box turn
  together whatever the boxes hold.
- **Past a neighbour,** between two of a row or column with others between them, it goes round those:
  on the right in a column, below in a row, 5mm outside that group's cells.
- **In a grid, and in no such group,** it goes between a right and a left side where the two
  overlap in height, else between a bottom and a top. It turns halfway between the two, and goes
  round 5mm outside them.
- **A side written**, as in `from: read.right`, is the side it leaves or comes to. The other end
  takes the side that needs the fewest turns, and of two such sides the one facing it.
- **A corner** is left by either of its two sides; **`center`** and a bare point by any way.

`turn-at: 8mm` is how far from its start the line first turns, where that needs no turn more, and
`corner: 2mm` rounds its turns. The line goes round the two objects it joins and, as above, those
between them in a row or column. It doesn't look for others in its way.

#### Labels on lines

What a `\line` holds is its label. The text is always level, also on a slanted line, and
`\newline` breaks it:

```litryn
\style(arrow, route: elbow, stroke: (end: arrow))
\page(chart, width: 160mm, height: 60mm){
  \group(x: 10mm, y: 10mm, arrange: column, gap: 1.5cm){
    \frame(found, inset: 3mm, stroke: black){File found?}
    \group(arrange: row, gap: 2cm){
      \frame(save, inset: 3mm, stroke: black){Save it}
      \frame(stop, inset: 3mm, stroke: black){Stop}
    }
    \line(from: found, to: save, style: arrow){Yes}
    \line(from: found, to: stop, style: arrow){No}
  }
}
```

- **Where it stands:** at the middle of the line's longest piece, and of equally long ones at the
  last. It is a quarter of its text size from the line: above a level piece and to the right of an
  upright one. On a slanted line it is above, or to the right where the line is steeper than 45
  degrees. Where the line goes round boxes, it stands on the outside.
- **`label-at:`** a share of the line, `20%`, or a length from its start, `5mm`. Lines that start
  together share their first piece, so a short length puts their labels on one another.
- **`label-side:`** `top`, `bottom`, `left` or `right` of the line, or `center`: on the line, which
  then stops on both sides of the text.
- **`label-style:`** the text style it is set in.

All three can stand in a style. A label takes no cell and no name of its own, and nothing makes
room for it but a drawing set in text or in a figure.

### \path, \move, \to, \close

| Command | Options | Meaning |
| --- | --- | --- |
| `\path` | subject `id`, `x, y, fill, stroke, overprint, anchor, align, span, layer`, wrap options, `style`; body of segments | Draws any outline; as a value, its outline. |

| Command | Options | Meaning |
| --- | --- | --- |
| `\move`, `\to`, `\close` | `\move`: `x, y`; `\to`: `x, y, via, controls, radius, direction, long`; `\close`: none | Path segments, only inside `\path`; `\to(x:, y:)` is straight, or curved: through `via`, towards two `controls`, or as an arc of `radius`. |

<!-- options: path, move, to -->
| Context | Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- | --- |
| path | `stroke` | The line along the outline: its paint, width, dashes and ends. | a line, as a rectangle's: a paint, a `\let` line's name, or a record of `paint`, `width`, `dash`, `cap`, `join`, `start` and `end`, but none of edges, and with `position` where every part of the outline is closed; the default line when omitted, none beside a fill that paints; also on a declared outline | the default line, 1pt black; none beside a fill that paints | — | its object style: its `style:` chain, then `for:` styles |
| path | `x` | How far right the point is that the path's own points are measured from. | a signed absolute Length, in the parent's coordinates: the origin of its segments; 0in when omitted | `0in` | — | no |
| path | `y` | How far down the point is that the path's own points are measured from. | a signed absolute Length, in the parent's coordinates: the origin of its segments; 0in when omitted | `0in` | — | no |
| move | `x` | How far right the point is. | a signed absolute Length in its path's coordinates, from -4096in to 4096in; both required; also on `\to` | required | — | no |
| move | `y` | How far down the point is. | a signed absolute Length in its path's coordinates, from -4096in to 4096in; both required; also on `\to` | required | — | no |
| to | `via.x` | How far right the point is that the curve passes through. | a signed absolute Length in its path's coordinates: a point the curve passes through halfway; its control point, 2 via - (start + end) / 2, stays within 4096in | required | — | no |
| to | `via.y` | How far down the point is that the curve passes through. | a signed absolute Length in its path's coordinates: a point the curve passes through halfway; its control point, 2 via - (start + end) / 2, stays within 4096in | required | — | no |
| to | `controls.x` | How far right the point is that the curve is drawn towards. | a signed absolute Length in its path's coordinates: one of the two points the curve is drawn towards | required | — | no |
| to | `controls.y` | How far down the point is that the curve is drawn towards. | a signed absolute Length in its path's coordinates: one of the two points the curve is drawn towards | required | — | no |
| to | `radius.x` | Half of how wide the ellipse is that the piece runs along. | a positive absolute Length, up to 4096in | required | — | no |
| to | `radius.y` | Half of how tall the ellipse is that the piece runs along. | a positive absolute Length, up to 4096in | required | — | no |
| to | `via` | A point that the curve passes through halfway; without one the piece is straight. | a record of `x` and `y`: a point the curve passes through halfway | none: a straight line | — | no |
| to | `controls` | Two points the curve is drawn towards: first leaving its start, then nearing its end. | a list of two records of `x` and `y`: the curve leaves its start towards the first and comes to its end from the second | none: a straight line | — | no |
| to | `radius` | The radius of the circle that the piece runs along, as an arc. | a positive absolute Length, or a record of `x` and `y`, an ellipse's two: the piece is an arc, and a radius less than half as long as the way to its end does not reach | none: a straight line | — | no |
| to | `direction` | Which way round the arc runs. | clockwise or counterclockwise, beside `radius` | `clockwise` | — | no |
| to | `long` | Whether the arc takes the longer way round to its end. | a Boolean, beside `radius` | `false` | — | no |
<!-- options:end -->

`\path` draws any outline from its segments, open or closed, or describes it as a value.

```litryn
\path(x: 77mm, y: 103mm, fill: weed){\to(x: 0mm, y: 16mm) \to(x: 18mm, y: 16mm) \close}
```

#### Exact behaviour

A path's body holds only segments, and segments exist only there: `\move` starts an outline,
`\to` draws to a point, straight or curved, and `\close` closes the outline. A path's first
outline starts at its origin, its `x` and `y`, and its points are in its own coordinates. A fill closes an open outline; a stroke does not.
Arrowheads stand on its first outline's start and its last outline's end.

A `\to` curves in one of three ways:

- `via:` is a point the curve passes through halfway.
- `controls:` is a list of two points: the curve leaves its start towards the first and comes to
  its end from the second.
- `radius:` makes it an arc of a circle, or with `(x:, y:)` of an ellipse, that ends at its point.
  Two arcs of a radius join two points in each direction, and `direction: counterclockwise` and
  `long: true` choose among them; by itself an arc runs clockwise, the shorter way round.

An arc is drawn as curves of at most 45 degrees, which stay within 1/200,000 of its radius. One
that ends where it starts draws nothing.

```litryn
\path(x: 50mm, y: 50mm, fill: rust){
  \to(x: 8mm, y: 0mm) \to(x: 0mm, y: -8mm, radius: 8mm, long: true) \close
}
```

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| A path's body written wrongly | 3066 | anything but segments, drawing nothing, a `\move` not followed by a `\to`, a `\close` with nothing to close or followed by anything but a `\move`, a segment outside a `\path` |
| An outline too large | 3017 | more than 4,096 segments, or a point beyond 4096in |
| A curve written wrongly | 3436 | more than one of `via`, `controls` and `radius`, `controls` that are not two points, a radius not above zero, `direction` or `long` without a radius; what is written wrongly is left out |
| A radius that does not reach | 3437 | less than half as long as the way from the arc's start to its end: the piece is drawn straight |
| An arrowhead on a closed end | 3069 | at the part |

### \union, \intersect, \subtract

| Command | Options | Meaning |
| --- | --- | --- |
| `\union{…}`, `\intersect{…}`, `\subtract{…}` | the options of `\path` | Combine outlines; drawn, or used as a value. `\subtract` removes later children from the first. |

<!-- options: union -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `x` | How far right of its page's or group's left edge it stands. | a signed absolute Length, in the parent's coordinates: where a boolean is drawn; 0in when omitted; also on `\intersect`, `\subtract` | `0in` | — | no |
| `y` | How far below its page's or group's top edge it stands. | a signed absolute Length, in the parent's coordinates: where a boolean is drawn; 0in when omitted; also on `\intersect`, `\subtract` | `0in` | — | no |
<!-- options:end -->

The boolean commands combine outlines into one, drawn where written in a page's tree or used as a
value.

```litryn
\let(lens: \intersect{\ellipse(width: 30mm, height: 30mm)
  \ellipse(x: 15mm, width: 30mm, height: 30mm)})
\page(mark){
  \subtract(x: 20mm, y: 20mm, fill: rust){\rectangle(width: 40mm, height: 40mm) \lens(x: 5mm)}
}
```

#### Exact behaviour

A boolean's body holds at least two outlines, each a geometry call or a declared outline written
as a command, offset by its `x` and `y`. `\subtract` is the first minus the others. An empty
result paints nothing and clips everything.

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| A boolean written wrongly | 3015 | fewer than two outlines, or anything else in its body |
| An outline too large | 3017 | more than 16 operands, or nested more than 8 deep |

### \artwork, \body, \choice

| Command | Options | Meaning |
| --- | --- | --- |
| `\artwork` | subject `name`, `inputs` | A reusable visual composition, with private stories; `\body` marks where a use's text goes. |
| `\body` | — | Inside an artwork's story or frame: the text of the use being drawn. |
| `\choice` | subject `values` (a list) | A choice in `inputs:`, the first value the default: `side: \choice([left, right])`. |

<!-- options: artwork, choice -->
| Context | Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- | --- |
| artwork | `name` | The name that places the artwork when it is written as a command. | a name, the subject: what is written as a command to place the artwork | required: its name | — | no |
| artwork | `inputs` | What can be set each time the artwork is placed, each with its default or its type. | a record of the artwork's inputs, each a name and its default, or its type where it has none (LANGUAGE §3) | `()` | — | no |
| choice | `values` | The words or values to choose from; the first is taken when none is given. | a list of words or of values of one kind, the subject: what an input may be, the first when none is given | required | — | no |
<!-- options:end -->

<!-- options: artwork's use -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `x` | How far right of its page's or group's left edge it stands. | a signed absolute Length, where one use places its artwork; 0in when omitted | `0in` | — | no |
| `y` | How far below its page's or group's top edge it stands. | a signed absolute Length, where one use places its artwork; 0in when omitted | `0in` | — | no |
| `width` | Scales the artwork to this width; its height follows. | a positive absolute Length scaling its artwork's natural size in proportion; not with `height`; on a use in text or a figure's picture too | its artwork's natural size: the far corner of what it draws, from its origin | — | no |
| `height` | Scales the artwork to this height; its width follows. | a positive absolute Length scaling its artwork's natural size in proportion; not with `width`; on a use in text or a figure's picture too | its artwork's natural size: the far corner of what it draws, from its origin | — | no |
<!-- options:end -->

| Command | Options | Meaning |
| --- | --- | --- |
| a declared artwork, `\name` | `x, y, width` or `height, anchor, layer, style, alt`, wrap options, the artwork's inputs; body: text for `\body` | Places the whole artwork at its natural size or scaled. |

An artwork is a reusable composition, declared at the root and placed whole by writing its name as
a command: on a page, in text, as a decoration or as a mask.

```litryn
\artwork(header, inputs: (tone: sand)){
  \rectangle(width: 112mm, height: 12mm, fill: tone)
  \frame(x: 4mm, y: 3mm, width: 104mm, height: 6mm){\body}
}
\page(results){\header(x: 18mm, y: 10mm, tone: rust){Results}}
```

#### Exact behaviour

- An artwork paints nothing by itself; each use draws it with its inputs (the
  [inputs grammar](#3-the-vocabulary)), defaults for the rest, and varies only through them, its
  size and its own options.
- `\body`, in an artwork's story or frame text, shows the use's body; a use without a body shows nothing
  there. An artwork's frame text is composed again for each use, so it may hold `\page-number`.
  Ids inside an artwork are private to it.
- `\choice` stands only in `inputs:` ([Names](#names)).
- [PUBLISHING](PUBLISHING.md#reusable-compositions) gives how uses and their text are drawn.

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| A required input not given | 3196 | at the use, the decoration or `mask:` naming the artwork |
| An input of the wrong kind | 3049 | a value of another kind, or a word its choice lacks, at the value |
| A drawing with text used where it cannot compose | 3019 | an artwork with text inside another artwork, or it, a group or a line with text in repeated text: that of an artwork, or of a drawing in text <!-- refused 3019: \page(p){\line(x: 1mm, y: 1mm, to: (x: 30mm, y: 1mm)){a \line(to: (x: 9mm, y: 0mm)){b \line(to: (x: 5mm, y: 0mm)){c}}}} --> |
| An artwork using itself | 3401 | directly or through other artworks: the artwork left out |
| A use whose text moves it | 3273 | its frames' text changes the line it stands in |

### \group

| Command | Options | Meaning |
| --- | --- | --- |
| `\group` | subject `id`, `alt, x, y, width, height, area, anchor, align, span, arrange, columns, rows, gap, fit, content-align, rotation, scale, skew, origin, matrix, clip, mask, opacity, blend, shadow, glow, feather, layer`, wrap options, `style` | Arranges, fits, transforms, clips, masks and applies effects to its children. With no options it changes nothing. |

<!-- options: group -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `area` | Gives the group the place and size of a part of its page, such as `margins`. | page, bleed, margins, header or footer: that box of its page as a top-level group's position and size, instead of x, y, width and height; in an artwork, one box for every page it decorates | its box from x, y, width and height | — | no |
| `x` | How far right of its page's or group's left edge it stands. | a signed absolute Length, in the parent's coordinates; 0in when omitted | `0in` | — | no |
| `y` | How far below its page's or group's top edge it stands. | a signed absolute Length, in the parent's coordinates; 0in when omitted | `0in` | — | no |
| `origin.x` | How far right the point is that the group turns and scales about. | a signed absolute Length, in the group's local coordinates | `0in` | — | no |
| `origin.y` | How far down the point is that the group turns and scales about. | a signed absolute Length, in the group's local coordinates | `0in` | — | no |
| `rotation` | Turns the group counter-clockwise. | an Angle, counter-clockwise, from -360deg to 360deg | `0deg` | — | no |
| `skew` | Slants the group by an angle. | an Angle below 90deg in magnitude, the vertical axis turned counter-clockwise (the horizontal shear, as InDesign's shear angle), or a record of `x` and `y` Angles, `y` turning the horizontal axis; between the group's turn and its scale | `0deg` | — | no |
| `skew.x` | How far the upright lines lean, by an angle. | an Angle below 90deg in magnitude; both axes are required | required | — | no |
| `skew.y` | How far the level lines lean, by an angle. | an Angle below 90deg in magnitude; both axes are required | required | — | no |
| `scale` | Makes the group larger or smaller; a negative share mirrors it. | a Ratio of magnitude 1% to 10000% of local size, negative to reflect, or a record of `x` and `y` | `100%` | local size | no |
| `scale.x` | Makes the group wider or narrower. | a Ratio of magnitude 1% to 10000% of local size; both axes are required | required | local size | no |
| `scale.y` | Makes the group taller or shorter. | a Ratio of magnitude 1% to 10000% of local size; both axes are required | required | local size | no |
| `opacity` | How far what lies beneath shows through: 100% hides it. | a Ratio from 0% to 100% of the finished group; also on an object style | `100%` | the finished group's alpha | its object style: its `style:` chain, then `for:` styles |
| `blend` | How the group's colours mix with what lies beneath it. | `normal`, `multiply`, `screen`, `overlay`, `darken`, `lighten`, `color-dodge`, `color-burn`, `hard-light`, `soft-light`, `difference`, `exclusion`, `hue`, `saturation`, `color` or `luminosity`: how the finished group composites into what lies beneath it; also on an object style | `normal` | — | its object style: its `style:` chain, then `for:` styles |
| `shadow` | A shadow behind the group: a colour, or its paint, offset, blur and opacity. | a colour (RGB, grey, CMYK, Lab or a spot), or a record of `paint` (also a gradient, spanning the effect's pixels, when blurred), `offset` (`x`, `y`), `blur` (a length, 0 for a hard edge drawn as vector) and `opacity` merged over `(paint: black, offset: (x: 1mm, y: 1mm), blur: 1mm, opacity: 75%)`: drawn after the group's transform, before its opacity and blend; also on an object style | no shadow | — | its object style: its `style:` chain, then `for:` styles |
| `shadow.paint` | The colour or the gradient of the shadow. | a colour or a tint, or a gradient, spanning the effect's pixels, when it is blurred; also on an object style | `black` | — | no |
| `shadow.offset` | How far the shadow falls beside the group. | a record of `x` and `y`, on the page however the group is turned; also on an object style | `(x: 1mm, y: 1mm)` | — | no |
| `shadow.offset.x` | How far to the right the shadow falls. | a signed absolute Length; also on an object style | `0mm` | — | no |
| `shadow.offset.y` | How far down the shadow falls. | a signed absolute Length; also on an object style | `0mm` | — | no |
| `shadow.blur` | How soft the edge of the shadow is; 0mm draws a hard one. | a nonnegative absolute Length; also on an object style | `1mm` | — | no |
| `shadow.opacity` | How strong the shadow is: 100% hides what lies beneath. | a Ratio from 0% to 100%; also on an object style | `75%` | — | no |
| `glow` | A glow round the group: a colour, or its paint, blur and opacity. | a colour (RGB, grey, CMYK, Lab or a spot), or a record of `paint` (also a gradient, spanning the effect's pixels, when blurred), `blur` (a length, 0 for a hard edge) and `opacity` merged over `(paint: white, blur: 2mm, opacity: 75%)`: drawn behind the group, unmoved; also on an object style | no glow | — | its object style: its `style:` chain, then `for:` styles |
| `glow.paint` | The colour or the gradient of the glow. | a colour or a tint, or a gradient, spanning the effect's pixels, when it is blurred; also on an object style | `white` | — | no |
| `glow.blur` | How soft the edge of the glow is; 0mm draws a hard one. | a nonnegative absolute Length; also on an object style | `2mm` | — | no |
| `glow.opacity` | How strong the glow is: 100% hides what lies beneath. | a Ratio from 0% to 100%; also on an object style | `75%` | — | no |
| `feather` | Fades the group out along its edges. | a positive absolute Length: the group drawn through a soft mask of its own coverage, opaque well inside and fading to nothing at its edge; also on an object style | no feather | — | its object style: its `style:` chain, then `for:` styles |
| `clip` | Shows only what lies inside the group's box or an outline. | `bounds`, the group's box; `outline`, its children's combined outline; a geometry call, `\ellipse(width: 1in, height: 1in)`, or a declared outline's name, in the group's coordinates after fitting | unclipped | — | no |
| `width` | The width of the group's box. | a positive absolute Length, with `height`: the group's box at its origin, before its transform | required with `height`; neither is no box | — | no |
| `height` | The height of the group's box. | a positive absolute Length, with `width`: the group's box at its origin, before its transform | required with `width`; neither is no box | — | no |
| `fit` | How the group's content is scaled into its box. | `contain`, `cover` or `stretch`, with a box: the children's bounds scaled into it | unfitted: nothing scaled | — | no |
| `content-align` | Where the content stands in the group's box, or in each cell of an arrangement. | one of nine positions, `top-left`, `top`, `top-right`, `left`, `center`, `right`, `bottom-left`, `bottom` or `bottom-right`, with `fit` or `arrange`: where the fitted bounds stand in the box, and each arranged child in its cell; `center` when omitted | `center` | — | no |
| `arrange` | Places the children side by side, one below another, or in a grid. | none, `row`, `column` or `grid`, first in processing order: the children one after another from (0, 0) in cells as wide as each column's widest and as tall as each row's tallest child, whatever their own x and y; none when omitted, each child at its own x and y | `none` | — | no |
| `columns` | How many columns the grid has. | a grid's columns, a whole number from 1 to 65535, instead of `rows`; a grid needs one | required for a grid, or `rows` | — | no |
| `rows` | How many rows the grid has. | a grid's rows, a whole number from 1 to 65535, instead of `columns`; filled row by row | required for a grid, or `columns` | — | no |
| `gap` | The space between arranged children. | the space between arranged children, a nonnegative absolute Length, with `arrange`; zero when omitted | `0pt` | — | no |
| `mask` | An artwork or a group that lets this group show only where it is painted. | a declared artwork, or a group written in place, mask: \group{...}, whose alpha shows what it masks | no mask | — | no |
| `matrix[0]` | The first of the six numbers that place, turn and scale the group. | a Scalar from -10000 to 10000, the first of `[a, b, c, d, e, f]`; the map must not be singular | required: a matrix has six values | — | no |
| `alt` | What the drawing shows, for readers who cannot see it; empty text marks decoration. | a String describing it in text; an empty String marks decoration; also on an artwork's use | absent | — | no |
| `origin` | The point the group turns and scales about. | a record of `x` and `y`: the point the group turns and scales about, in its local coordinates | `(x:0in,y:0in)` | — | no |
| `matrix` | Six numbers that turn, scale and move the group, in place of the options that do. | a list, `[a, b, c, d, e, f]`, four Scalars and two Lengths: the whole transform, instead of the other options that turn, scale and move | no transform | — | no |
<!-- options:end -->

A group does to its ordered children, in the [fixed order](#5-visual-composition), everything a
leaf does not.

```litryn
\group(x: 18mm, y: 40mm, width: 50mm, height: 35mm, fit: cover, clip: bounds, rotation: 5deg,
       shadow: (blur: 2mm), alt: "The quay at dawn"){\image("images/quay.jpg")}
```

#### Exact behaviour

- **Arrange** places children in cells whatever their own `x` and `y`; unarranged, they keep
  their positions. In a grid an empty `\group{}` keeps its cell empty.
- **Fit** never clips and never recomposes text; `content-align` is distinct from the paragraph
  property `align`.
- **Clip** and **mask** apply in the group's coordinates after fitting.
- **Transform**: `matrix` replaces `x`, `y`, `rotation`, `scale`, `skew` and `origin`, in the
  y-down convention of PDF and SVG.
- **Effects** are records merging by part, or just a paint: `shadow: black`. Output rasterizes
  shadow, glow and feather, which have no vector form in PDF, at the export resolution, as InDesign
  does; everything else stays vector.
- **Layers**: `layer: images` names the layer a page's top-level child belongs to (§7).
- [PUBLISHING](PUBLISHING.md#visual-composition) gives the exact arithmetic of each step.

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| Groups nested too deep | 3011 | more than 15 groups, what they hold the 16th level |
| A transform written twice | 3415 | `matrix` beside `x`, `y`, `rotation`, `scale`, `skew` or `origin`: the map left out, the named ones kept |
| A matrix of another form | 3424 | a `matrix` that is no list of six values |
| A box written wrongly | 3062 | `width` without `height`; `fit` or `clip: bounds` without a box; `content-align` without `fit` or `arrange` |
| Children without exact bounds | 3063 | in a fitted or arranged group: an empty one, `area:` leaves or decorations |
| An arrangement written wrongly | 3185 | another word; a count on a row or column; both counts, or a grid with neither; `gap` without `arrange` |
| A clip written wrongly | 3015 | a record, or a declared outline written as a call |
| `clip: outline` without an outline | 3186 | no child with an area, a use of an artwork or text inside, a group inside with its own clip |
| Another blend | 3095 | |
| An effect's paint or size | 3129, 3130 | a hard effect's gradient; a negative blur or a feather not positive |
| What an effect cannot draw | 3131, 3132, 3133 | a placed PDF page inside; a place with no map to the page; too large to draw |

### \linear-gradient, \radial-gradient, \tint

| Command | Options | Meaning |
| --- | --- | --- |
| `\linear-gradient`, `\radial-gradient` | subject `stops` (a list); `\linear-gradient` also `angle` | Gradient fills as values: `\linear-gradient([harbour-blue, sand], angle: 90deg)`, evenly spaced, or `(at: 30%, paint: sand)` records for exact positions. |
| `\tint` | subject `color` (or the colour's parts), `amount` | A tint of a colour, as a value: `fill: \tint(rust, amount: 40%)`, `\tint(c: 0%, m: 60%, y: 90%, k: 0%, amount: 40%)`. |

<!-- options: linear-gradient, tint -->
| Context | Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- | --- |
| linear-gradient | `stops` | The colours in order, evenly spaced or each with its own place. | a list of two or more colours, evenly spaced, or of records of `paint` and `at`, the subject; also on `\radial-gradient` | required | — | no |
| linear-gradient | `stops.paint` | The colour at that place of the gradient. | a colour or a tint; the stops of one gradient share a colour space; also on `\radial-gradient` | required | — | no |
| linear-gradient | `stops.at` | How far along the gradient the colour is. | a Ratio from 0% to 100%, none below the one before it; also on `\radial-gradient` | required | — | no |
| linear-gradient | `angle` | The way the colours change: 0deg from left to right, turning counter-clockwise. | an Angle: the way its colours change, 0deg from left to right, counter-clockwise | `0deg` | — | no |
| tint | `color` | The colour, by name or by its parts. | a colour, the subject: a built-in or declared one's name, a record of its parts, or its parts written in its place; also on `\color` | required, or the colour's parts | — | no |
| tint | `amount` | How much of the colour is left: 100% is all of it. | a Ratio from 0% to 100%: how much of the colour is left | required | ratio: the colour | no |
<!-- options:end -->

Gradients and tints are paint values, written where a fill or a line's paint is expected.

```litryn
\let(dusk: \linear-gradient([harbour-blue, sand], angle: 90deg))
\page(cover){
  \rectangle(area: bleed, fill: dusk)
  \rectangle(x: 18mm, y: 18mm, width: 40mm, height: 20mm, fill: \tint(rust, amount: 40%))
}
```

#### Exact behaviour

A gradient spans its object's box, a linear one side to side along its angle (counter-clockwise
from pointing right) and a radial one from the centre to the corners, holding its end colours
beyond; its stops share one colour space. A tint of a spot stays that ink.
[PUBLISHING](PUBLISHING.md#shared-values) gives how tints and stops are computed.

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| A gradient written wrongly | 3061 | fewer than two stops, stops out of order or in colour spaces that do not mix, or a gradient where only a colour is taken |
| A colour written wrongly | 3059 | at the wrong part |
| A colour where a number belongs | 3060 | |

## 6. Styles

### \style

| Command | Options | Meaning |
| --- | --- | --- |
| `\style` | subject `name`, `for, base`, any properties, `indent-next`, and of a counter `numbering, mark-style, label-style, label-separator, reset-at` | A reusable bundle of options: paragraph, character and object styles in one (§6). |

<!-- options: style -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `name` | The name that text and objects take the style by. | a name, the subject: what `style:` and `base:` name the style by | none: a style with `for:` alone | — | no |
| `for` | What has this style without naming it, such as `\heading(level: 2)`. | an element, `\heading`, `\heading(level: 2)` or `\frame`: the style is the look of every one of them (LANGUAGE "Matching") | none: it applies where it is named | — | no |
| `base` | The style that gives whatever this one leaves out. | a declared style's name: what this style sets nothing for is taken from there | none | — | no |
| `reset-at` | The heading at which the counter starts again. | none, or a heading, `\heading(level: 1)`: where the counter of what the style is for starts again | the headings its format reads | — | no |
<!-- options:end -->

A style is a named set of property values; paragraph, character and object styles are one
mechanism. `for:` makes it the default look of every matching element, and `base:` builds it on
another style.

```litryn
\style(body, font-size: 11pt, leading: 15pt)
\style(for: \heading(level: 2), font-size: 16pt, keep-with-next: 2)
\style(callout, base: body, fill: (gray: 10%), inset: 3mm)
\style(for: \frame, inset: 2mm)
```

#### Properties

The properties a style sets, by the element that reads them ([value matrix](VALUE_MATRIX.md)).

**Text**

<!-- options: text, named text -->
| Context | Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- | --- |
| text | `font-family` | The font. In a list, each character takes the first font that has it. | a String naming a family, or a list of them in order: each character takes the first family with a face holding it, then the release fallback (LANGUAGE "Selection") | Tinos | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `underline` | A line under the text: `true`, a colour, or a line with its own width and dashes. | none, true, or a line: a paint (a colour, a tint, or a gradient spanning the frame the text stands in, as gradient text's does), a `\let` line's name or a record of `paint`, `width` (a positive length, an em the text's own; without it the face's, its text-stroke along its edges), `offset` (from the baseline down to the line's centre, an em too), `dash` (on and off lengths from each run's start) and `skip` (a Boolean: cut round each glyph's ink it crosses, the default, or `false`, whole), merging by part with the underline it overrides; `true` is the face's line in the text's colour, its gradient too; cut round descenders unless `skip: false`, never over Han, kana, Bopomofo or Hangul; inherited | `none` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `overline` | A line above the text: `true`, a colour, or a line with its own width and dashes. | none, true, or a line as `underline` takes it (its offset from the baseline down, so above it negative; `skip` too, cut round the ink it crosses unless `false`), merging by part with the overline it overrides; `true` is the face's line at the ascender in the text's colour; inherited | `none` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `strike` | A line through the text: `true`, a colour, or a line with its own width and dashes. | none, true, or a line as `underline` takes it but `skip` (a strike is never cut) (its offset from the baseline down, so above it negative), merging by part with the strike it overrides; `true` is the face's strike from its OS/2 metrics in the text's colour, as `\strike{…}` writes it; inherited | `none` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `overprint` | Which of the text's paints print over what lies under them instead of replacing it. | none, fill, stroke or both: which of the text's paints print over what is under them in the PDF, its fill or its text-stroke; unset, text in the built-in black overprints its fill and other text knocks out; `none` knocks out even the built-in black; inherited apart from the colour; a drawn shape's object style reads the same name | unset: the built-in black overprints its fill, other colours knock out | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `text-stroke` | A line drawn along the letters' outlines. | none, a paint, or a line of `paint`, `width` (1pt) and `join` (miter, round or bevel), merging by part with the stroke it overrides: the glyphs' outlines stroked over their fill by a pen of that width on the page (an em the text's own), whatever the glyph's own scale, and its lines along their edges, but those with a width of their own; without a paint, in the text's colour; one colour, never a gradient (gradient text's stroke takes a paint of its own); it overprints where `overprint` is stroke or both; inherited | `none` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `text-stroke.paint` | The colour the letters' outlines are drawn in. | a colour or a tint, never a gradient, or none | the text's colour | — | no |
| text | `baseline-shift` | Raises the text above its line; a negative length lowers it. | a Length, absolute from -1000pt to 1000pt and em from -100em to 100em: the glyphs and the lines drawn with them raised (negative: lowered) from the baseline, never the line's extents; zero is none | `0pt` | em: the text's own font size | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `horizontal-scale` | Makes the letters wider or narrower, their height unchanged. | a Ratio from 1% to 1000%: each glyph's width and advance scaled, its height kept, so lines break on the scaled widths; 100% is none | `100%` | ratio: the glyph's own width | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `vertical-scale` | Makes the letters taller or shorter, their width unchanged. | a Ratio from 1% to 1000%: each glyph's height scaled from its baseline, its advance and the line's extents kept; 100% is none | `100%` | ratio: the glyph's own height | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `slant` | Leans the letters by an angle, for a font that has no italic. | an Angle from -85deg to 85deg: each glyph sheared about its baseline, positive leaning forward, its advance kept; zero is none | `0deg` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `font-width` | A narrower or wider version of the font, where it has one; 100% is normal. | a Ratio from 1% to 1000% in tenths of a percent (100% normal): a declared face of that width, or a variable face whose width axis covers it | `100%` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `color` | The colour of the text, or a gradient across it. | a colour: a record of `r`, `g` and `b` (each a whole number from 0 to 255), of `c`, `m`, `y` and `k` (shares), of `l`, `a` and `b` (Lab), `(gray: 40%)`, a spot ink `(spot: "Name", fallback: CMYK)`, a built-in colour's name, a `\let` colour or `\tint(colour, amount: 40%)`, or a gradient, named or in place, spanning the box of the frame the text stands in (its lines in its colour paint the gradient; its text-stroke needs a paint of its own); the built-in black, which overprints, when no one sets it | the built-in black, which overprints | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `caps` | Sets the letters as small capitals or as capitals. | none, small, all-small or all (letters set as capitals) | `none` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `digits` | Digits as tall as capitals (`lining`), or rising and falling like letters (`oldstyle`). | default, lining or oldstyle | `default` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `digit-spacing` | Digits all of one width, for columns (`tabular`), or each of its own (`proportional`). | default, proportional or tabular | `default` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `ligatures` | Joins letters such as f and i into one shape, where the font has it. | a Boolean; true is the face's default | `true` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `discretionary-ligatures` | Turns on the font's ornamental joined letters. | a Boolean | `false` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `kerning` | How the space between two letters is adjusted: as the font says, by their shape, or not. | metrics, none or optical (spacing read from the letters' outlines) | `metrics` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `fractions` | Sets numbers with a slash, such as 1/2, as fractions. | a Boolean | `false` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `ordinals` | Raises the letters in 1st or 2nd, where the font has them. | a Boolean | `false` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `swash` | Turns on the font's letters with flourishes. | a Boolean | `false` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `tracking` | Adds the same space after every letter; a negative one tightens the text. | an em Length from -0.1em to 1em: fixed letter spacing after each cluster but a word space and its line's last, never scaled; zero is none | `0em` | em: the text's own font size | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `math-font` | The font that maths is set in. | a String naming a declared family whose face has an OpenType MATH table: the face maths is set in | the release's maths face, STIX Two Math | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `language` | The language of the text, which chooses its hyphenation and letter forms. | a String or unqualified Symbol language tag | `"en-US"` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `font-weight` | How bold the letters are: 400 is regular, 700 bold. | a whole number from 1 to 1000 (400 regular, 700 bold): a declared face of that weight, or a variable face whose weight axis covers it | `400` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `italic` | Sets the text in italics; `toggle` makes it upright inside italic text. | a Boolean, or toggle: italic over upright text, upright inside italic | `false` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| named text | `font-size` | The size of the letters. | a positive Length; em is the receiving font size | `12pt` | em: parent font size | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `features` | OpenType features by their tags: `"zero"` turns one on, `"-calt"` turns one off. | a String, or a list of them: the tags of OpenType features no other option sets, `"zero"` on and `"-calt"` off (LANGUAGE "OpenType") | none | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| text | `stylistic-sets` | The numbers of the font's sets of alternative letter shapes to use. | a whole number from 1 to 20, or a list of them: the font's stylistic sets that are on | none | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
<!-- options:end -->

**Paragraph**

<!-- options: paragraph -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `leading` | The distance from one line to the next. | a positive Length, absolute or in em of each line's largest text, inherited as written (LANGUAGE §6) | 1.2em, a line growing for taller content | em: the line's largest font size | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `space-before` | The space above the paragraph. | a nonnegative Length, absolute or in em of the paragraph's own font size, inherited as written (LANGUAGE §6) | 0pt; a heading's 12pt, a caption's and an equation's 6pt, a contents' entries' 0pt | em: its own font size | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `space-after` | The space below the paragraph. | a nonnegative Length, absolute or in em of the paragraph's own font size, inherited as written (LANGUAGE §6) | 6pt; a caption's 12pt (6pt above its picture or rows), an equation's 12pt, a contents' entries' 2pt | em: its own font size | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `break-before` | Starts the element, its first paragraph, in a new column, frame or page. | none or the Symbol column, frame, page, left or right (left and right with a binding) | `none` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `keep-with-next` | How many lines of the next paragraph must follow in the same column. | a whole number: the next paragraph's first lines kept in the column of this one's last line, all of them when it has fewer; 0 keeps none; a heading's is 1 unless set (LANGUAGE §6) | `0` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `keep-together` | Keeps all lines of the paragraph in one column. | a Boolean: its lines stand in one column, unless its keep group opens at a column's top (LANGUAGE §6) | `false` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `balance-lines` | Makes the paragraph's lines about equally long, as for a heading. | a Boolean: a ragged paragraph's lines, at the fewest lines, as even as they can be; a heading's is true unless set (LANGUAGE §6) | `false` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `orphans` | The fewest lines left at the foot of a column when the paragraph breaks across two. | a whole number from 0 to 8: the fewest lines before a split, 0 or 1 for any (LANGUAGE §6) | `2` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `widows` | The fewest lines carried to the next column when the paragraph breaks across two. | a whole number from 0 to 8: the fewest lines after a split, 0 or 1 for any (LANGUAGE §6) | `2` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `tab-size` | The distance between tab stops where the paragraph sets none. | a positive absolute Length: the default stops' spacing (LANGUAGE §4) | four spaces of the tab's font | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `drop-cap` | How many lines the large first letters reach down. | a whole number from 1 to 10: the lines the paragraph's first letters drop (LANGUAGE §4) | no drop cap | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `drop-cap-letters` | How many letters of the first word are set large. | a whole number from 1 to 8: the grapheme clusters of the first word a drop cap takes | `1` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `drop-cap-style` | The style of the large first letters. | a declared style's name: the drop cap letters' font, weight, colour and features over the paragraph's text (never its size) | the paragraph's text | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `split` | Sets the paragraph in this many narrow columns side by side. | none, or a whole number, 2 or more: lanes of one width side by side in the paragraph's column, filled in order to the least height (LANGUAGE §4) | `none` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `split-gutter` | The space between the columns of a split paragraph. | a nonnegative Length or em: the space between a split paragraph's lanes, an em of the paragraph's own font size | `1em` | em: its own font size | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `marker-gap` | The space between an item's marker and its text. | a nonnegative Length, absolute or em of the item's font size: from a list item's marker to its text, 0.5em unless set (LANGUAGE §6) | `0.5em` | em: the item's font size | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `hyphenate-min-word` | The fewest letters a word must have to be hyphenated. | a whole number from 1 to 32: the fewest letters a word needs to break (LANGUAGE §6) | `1` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `hyphenate-min-before` | The fewest letters of a word left before its hyphen. | a whole number from 1 to 16: the fewest letters before an automatic hyphen (LANGUAGE §6) | the patterns' own: en-us 2, da 2 | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `hyphenate-min-after` | The fewest letters of a word carried to the next line. | a whole number from 1 to 16: the fewest letters after an automatic hyphen (LANGUAGE §6) | the patterns' own: en-us 3, da 2 | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `hyphenate-limit` | How many lines in a row may end with a hyphen; 0 sets no limit. | a whole number of zero or more: the most consecutive lines that may end in a hyphen before an automatic one is barred, 0 for no limit; an authored \- counts and is never barred (LANGUAGE §6) | `3` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `hyphenate-capitalized` | Whether words that start with a capital are hyphenated. | a Boolean: whether a word starting with a capital breaks (LANGUAGE §6) | `true` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `hyphenate-zone` | Hyphenates a word only if the line would otherwise end with more space than this. | a nonnegative Length or em: an automatic hyphen ends a line only where ending it before the hyphen's word would leave more than this empty, an em of the paragraph's own font size; 0pt for anywhere (LANGUAGE §6) | `0pt` | em: its own font size | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `hyphenate-across` | Whether the last line of a column, frame or page may end with a hyphen. | a Boolean, or the Symbol spread: whether an automatic hyphen may end a column, frame or page; spread, everywhere but before a page turn (LANGUAGE §6) | `true` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `span` | How many of its frame's columns the paragraph runs across. | none, all, or a whole number, 2 or more: the columns of its frame the paragraph spans, the band of columns above it balanced (LANGUAGE §4) | `none` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `baseline-grid-align` | Stands the paragraph's lines on the document's baseline grid. | a Boolean: its lines stand on the document's baseline grid (LANGUAGE §4) | `false` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `start-indent` | Moves every line in from the side where lines start. | a nonnegative Length, absolute or in em of the paragraph's own font size; an item's or a quote's, 0.25in unless set, is added to the indent it stands in, as a contents' entries' is, 0.25in for each level below the first it lists (LANGUAGE §4) | `0pt` | em: its own font size | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `first-indent` | Moves the first line in; a negative length moves it out. | a signed Length, absolute or in em of the paragraph's own font size (its parts of one sign), added to the start indent of the paragraph's first line alone; negative hangs it, never before the start edge (LANGUAGE §4) | `0pt` | em: its own font size | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `end-indent` | Ends every line this far before the side where lines end. | a nonnegative Length, absolute or in em of the paragraph's own font size, narrowing every line at the end edge; an item's or a quote's, for a quote 0.25in unless set, is added to the indent it stands in (LANGUAGE §4) | `0pt` | em: its own font size | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `tab-stops.align` | How text stands at the tab stop. | start, end, center, decimal, left or right: how text stands at a tab stop written as a record; start when omitted | `start` | — | no |
| `tab-stops.at` | How far along the line the tab stop is. | a positive absolute Length, or end, the line's end; required: a stop without it is a problem at that stop | required | — | no |
| `tab-stops.leader` | The text that is repeated up to the tab stop, such as ". ". | a String | none | — | no |
| `tab-stops` | Where tabs stop along the line, how text stands there and what fills the gap. | an absolute Length, a stop's place; a record of its `at`, `align` and `leader`, the text that fills up to it; or a list of these | none: stops at every `tab-size` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
<!-- options:end -->

Set on their element alone, never inherited and no options of `\document`:

<!-- options: paragraph's own -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `marker` | The sign before a bulleted item, in place of the bullet. | a String of 1 to 15 bytes: a bulleted list item's marker in place of its bullet (LANGUAGE §6) | a bulleted item's: "•", "–" and "•" at nesting depths 1 to 3, then again | — | local (an element's own), named style chain, for: styles; never inherited |
| `first-line-style` | A style for whatever text stands in the paragraph's first line. | a declared style's name: its font, size, weight, italic, colour, OpenType features and tracking over the text of the paragraph's first line, as composition breaks it | the paragraph's text | — | local (an element's own), named style chain, for: styles; never inherited |
<!-- options:end -->

**Paragraph box**

<!-- options: paragraph box -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `fill` | The paint behind the paragraph. | a paint, as a frame's fill: a colour, a tint, a gradient or none; behind the paragraph's text, one box for adjacent paragraphs with the same box | `none` | — | local (an element's own), named style chain, for: styles; never inherited |
| `stroke` | The line round the paragraph, or along the edges it names. | a box's line, as a frame's stroke, or a record of its edges (paragraph rules); none when omitted | `none` | — | local (an element's own), named style chain, for: styles; never inherited |
| `corner` | How far the corners of the paragraph's box are rounded. | one radius, or a record of its corners, as a frame's; square when omitted and with edges | `0pt` | — | local (an element's own), named style chain, for: styles; never inherited |
| `inset` | The space between the edges of the paragraph's box and its text. | a nonnegative absolute Length, or a record of top, right, bottom and left merging with the default: left and right narrow and move the lines, top and bottom add space inside the box | 4pt at every edge with a fill, else at each edge the stroke draws; 0pt elsewhere | — | local (an element's own), named style chain, for: styles; never inherited |
| `box-width` | How wide the paragraph's box is: the column, its text, or a length. | the Symbol column (default) or text, or a positive absolute Length from the column's left edge; the box's width only, never the lines' | `column` | — | local (an element's own), named style chain, for: styles; never inherited |
<!-- options:end -->

**Composition**

<!-- options: composition -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `composer` | Chooses the line breaks for the whole paragraph at once, or line by line. | the Symbol paragraph or line | `paragraph` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `align` | Which side the lines keep to, or `justify` to fill the whole width. | the Symbol start, justify (a justified paragraph's last line at the start), center, end, center-justify (its last line centred), end-justify (its last line at the end), full-justify (every line justified, the last too), outside, inside, left or right | `start` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `direction` | Whether the paragraph is written from left to right or from right to left. | the Symbol ltr or rtl: the paragraph's writing direction, from its text when none is written | from its text: its first strong letter | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `hyphenate` | Whether words may be hyphenated at the end of a line. | a Boolean | `true` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `word-spacing` | How far the spaces between words may shrink and grow to fill a line. | a record of min, desired and max, each merging by name | `(min: 80%, desired: 100%, max: 133%)` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `word-spacing.min` | The narrowest a space between words may become. | a Ratio from 50% to 200% of each space's natural advance, in whole percents, at most the desired value | `80%` | ratio: natural space advance | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `word-spacing.desired` | The space between words that lines aim for. | a Ratio from 50% to 200% of each space's natural advance, in whole percents, from min to max | `100%` | ratio: natural space advance | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `word-spacing.max` | The widest a space between words may become. | a Ratio from 50% to 200% of each space's natural advance, in whole percents, at least the desired value | `133%` | ratio: natural space advance | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `glyph-scaling` | How far the letters may narrow and widen to fill a line. | a record of min, desired and max, each merging by name | `(min: 100%, desired: 100%, max: 100%)` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `glyph-scaling.min` | The narrowest the letters may become. | a Ratio from 98% to 102% of each glyph's natural advance, to 0.0001%, at most the desired value | `100%` | ratio: natural glyph advance | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `glyph-scaling.desired` | The letter width that lines aim for. | the Ratio 100%: desired glyph scaling other than 100% is not implemented | `100%` | ratio: natural glyph advance | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `glyph-scaling.max` | The widest the letters may become. | a Ratio from 98% to 102% of each glyph's natural advance, to 0.0001%, at least the desired value | `100%` | ratio: natural glyph advance | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `letter-spacing` | How far the space between letters may shrink and grow to fill a line. | a record of min, desired and max, each merging by name; the same space after every letter is `tracking` | `(min: 0%, desired: 0%, max: 0%)` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `letter-spacing.min` | The least space between letters. | a Ratio from -5% to 5% of the face's own space advance, to 0.01%, at most the desired value | `0%` | ratio: the face's own U+0020 advance, unexpanded | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `letter-spacing.desired` | The space between letters that lines aim for. | a Ratio from -5% to 5% of the face's own space advance, to 0.01%, from min to max | `0%` | ratio: the face's own U+0020 advance, unexpanded | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `letter-spacing.max` | The most space between letters. | a Ratio from -5% to 5% of the face's own space advance, to 0.01%, at least the desired value | `0%` | ratio: the face's own U+0020 advance, unexpanded | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `protrusion` | Lets punctuation hang out at the sides, so that the edges of the text look straight. | a Boolean | `false` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `protrusion-amounts.characters` | The characters that hang out by these amounts. | a nonempty String: each character of it takes its entry's left and right; required | required | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `protrusion-amounts.left` | How much of the character hangs out on the left. | a Ratio from 0% to 100% of the edge cluster's unexpanded advance, to 0.1%: what it hangs at a line's left edge; an entry sets left, right or both | the face's own amount, else microtype's | ratio: the edge cluster's unexpanded advance | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `protrusion-amounts.right` | How much of the character hangs out on the right. | a Ratio from 0% to 100% of the edge cluster's unexpanded advance, to 0.1%: what it hangs at a line's right edge; an entry sets left, right or both | the face's own amount, else microtype's | ratio: the edge cluster's unexpanded advance | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `scoring` | How lines and hyphens are weighed when the line breaks are chosen. | a record of whole-number coefficients | line-penalty 10; auto-hyphen-penalty 100 in justified text, else 5 | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `scoring.line-penalty` | The cost of each line: more makes paragraphs shorter. | a whole number from 0 to 1000000 | `10` | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `scoring.auto-hyphen-penalty` | The cost of each hyphen: more makes hyphens rarer. | a whole number from 0 to 1000000 | 100 in justified text, else 5 | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
| `protrusion-amounts` | How far each of some characters hangs out, in place of the usual amounts. | a record, or a list of them, each its `characters` and how far they hang out at the `left` and the `right` | the face's own amounts, else microtype's | — | local (an element's own), named style chain, for: styles, nearest enclosing element, document |
<!-- options:end -->

**Object style**

<!-- options: object style -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `wrap` | How the text of nearby frames goes round the object. | as an object's own `wrap`, read where each object is read: a drawn shape, group, image or artwork's use takes it unless it writes its own; ignored on an object that wraps nothing and on a frame | `none` | — | named style, for: styles (the object's own option first) |
| `wrap-gap` | The space kept free between the object and the text going round it. | as an object's own `wrap-gap`; ignored where the object has no wrap, its own or a style's | `0pt` | — | named style, for: styles (the object's own option first) |
| `wrap-side` | On which sides of the object the text runs. | as an object's own `wrap-side`; ignored where the object has no wrap, its own or a style's | `both` | — | named style, for: styles (the object's own option first) |
| `stroke.start` | The arrowhead at a line's start. | as `start` in a `\line`'s own `stroke`; ignored on everything but a line and a path | `none` | — | named style, for: styles (the object's own option first) |
| `stroke.end` | The arrowhead at a line's end. | as `end` in a `\line`'s own `stroke`; ignored on everything but a line and a path | `none` | — | named style, for: styles (the object's own option first) |
| `route` | Whether a line goes straight or with right angles. | as a `\line`'s own `route`; ignored on everything but a line | `straight` | — | named style, for: styles (the object's own option first) |
| `turn-at` | How far from its start a line with right angles first turns. | as a `\line`'s own `turn-at`; ignored on everything but a line | the middle of the gap it crosses | — | named style, for: styles (the object's own option first) |
| `label-at` | How far along a line its label stands. | as a `\line`'s own `label-at`; ignored on everything but a line with a label | the middle of its longest piece | the line's length | named style, for: styles (the object's own option first) |
| `label-side` | Which side of a line its label stands on. | as a `\line`'s own `label-side`; ignored on everything but a line with a label | above a level piece, right of an upright one | — | named style, for: styles (the object's own option first) |
<!-- options:end -->

`stylistic-sets` and `features` are under [OpenType](#opentype), and the tab stops' list under [Tab
stops and lists](#tab-stops-and-lists).

#### Exact behaviour

##### Named styles

**Declaring.** A style's properties are written flat as its options, and it needs a name, `for:` or
both. Each property its `base:` (a library's as `house.body`) leaves unset comes from that base,
nearest first, each on its own; a chain is of any length and never a cycle. Properties take
the same kinds and ranges in a library's styles and in Lua's `doc.format`
([SCRIPTING](SCRIPTING.md)).

**Applying.** `style: name` on an element; `\block(name){…}` round whole paragraphs;
`\format(name){…}` round text within a paragraph; `for:` for every matching element. Every visual
and text element takes `style:`, but `\paginate` and `\story` take `text-style:`
([Frames](#frames)).

##### Option classes

Every option is one of three classes:
- *property*: a style may set it, and resolution decides its value (typography, paint, effects,
  counter formats, wrap, frame and table settings);
- *identifying*: written on the element and named in `for:` to select it: a heading's `level`, a
  list's `kind`, a figure's `kind`. A list's `level` (its nesting depth) and a contents entry's
  `level` (its heading's) are only named in `for:`, nothing writes them;
- *element-only*: the element's identity, structure, placement and content (`id`, `x`, `width`,
  `area`, `through`, `anchor`, `alt`, `layer`, `file`, `style`, `target`, `show`, `which`, `from`,
  `contents`, `page-numbers`, …), written on the
  element alone.

A style setting an identifying or element-only option, or a property no element has, is refused.

##### What a style applies

An element takes the properties of its style that it has and ignores the rest, so one style may be a
paragraph's box and a frame's object style. What each element has:

| Element | Properties it takes |
| --- | --- |
| `\format`, `\link`, `\verb` | text |
| `\block`, `\heading`, `\quote`, `\title`, `\author`, `\list`, `\item`, `\caption`, `\verbatim`, a note, `\equation` | every class but an object's |
| `\table` (its `style:` and `header-style:`), `\row`, `\cell` | text, paragraph and composition, and the box properties each draws: a row `fill` and `stroke`, a table `corner` too, a cell `inset` too; a table its counter; a table's `align` [places it](#where-a-table-figure-or-equation-stands) |
| `\figure` | its counter, its wrap, its `align` and its `indent-next` |
| a style named by `first-line-style`, `drop-cap-style`, `mark-style` or `label-style` | text |
| `\document` (its `style:`) | text, paragraph and composition, those [that inherit](#the-inheritance-rule) |
| a frame, drawn shape, group, image or artwork's use | the object properties it reads ([Object styles](#object-styles)) |

A style that applies **nothing** on an element naming it (every property of it and its `base:` chain
one the element lacks: `\format(spaced)` with `spaced` setting only `space-before`) is refused at
its name, and a `for:` style applying nothing to what it names at its selector; a style with no
property at all is no error. A property of the document's own styles that **no use** applies is
warned of at the property, `\document`'s `style:` being a use too, and a wrap option given only to
objects that wrap nothing counting as unused. An object's `for:` style is held to what some object
reads; a Lua command's is not checked. Styles a script may name (quoted in Lua; in an option value a
quoted name is text) and a library's are not judged by the document's uses, and a style no use
reaches has the unused style's warning instead.

<a id="where-a-table-figure-or-equation-stands"></a>**Where a table, figure or equation stands.**
`align` in a table's, a figure's or an equation's style, or its `for:` style, says what it says on
the element: where the element stands across its column. It is not its text's: a table's cells keep
the alignment in force around the table, or their own, their row's, `header-style`'s or a
`for: \cell` style's. A justified `align` says no place: the element leaves it to its next style,
and the property counts as unused there (4047).

With no place of its own, such an element, and an object on lines of its own, stands where the
nearest element round it in the text says: an `\align` or a `\block`, a quote, a list or its item, a
cell by its own `align`, its style's, its row's or its column's. `\align(end){\table{…}}` sets the
table at the end of its column, and its cells' text at their ends. An element round it that is
justified says no place, and the next one round that is read; where none says one, it stands at the
centre. What the whole text is aligned to, by `\document` or by the `text-style:` of a paginate, a
story or a frame, places nothing, so setting justified text ragged leaves the figures where they
are, and a note's text starts afresh. A numbered equation stays at the centre where the place is
its number's.

##### Matching

`for:` names `\heading`, `\list`, `\item`, `\emph`, `\strong`, `\caption`, `\link`, `\verb`,
`\verbatim`, `\contents`, `\quote`, `\figure`, `\equation`, `\footnote`, `\endnote`, `\table`,
`\row`, `\cell`, a page's `\header` and `\footer` ([options](#headers-and-footers), not commands), an
object (`\frame`, a drawn shape, `\group`, `\image`; a declared outline is
matched as `\path`) or a Lua command, as a call with identifying options only; nothing else is a
`for:` target (a page producer takes options only, and `\strike`, `\underline`, `\color`,
`\format`, `\block` and `\align` write or apply a style). **Specificity** is the number of identifying
options in the call: `for: \list(kind: numbered, level: 2)` beats `for: \list(level: 2)`, which
beats `for: \list`, and `for: \contents(level: 2)`, the entries of level 2 headings, beats
`for: \contents`; an item's `for: \item` styles come before all its list's. At equal specificity
the document's styles (an included file's among them) beat a library's and a later `\use`'s beat an
earlier one's; within one of them a style built on another refines it, and two otherwise unrelated
styles setting one property on one element are refused there.

<!-- options: matched heading, matched list, matched figure -->
| Context | Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- | --- |
| matched heading | `level` | Only those that deep: `for: \heading(level: 2)`. | a whole number from 1 to 6; of any level when omitted; also on a matched list, a matched contents | of any level | — | no |
| matched list | `kind` | Only those with bullets, or only those with numbers. | bulleted or numbered; of either kind when omitted | of either kind | — | no |
| matched figure | `kind` | Only the figures of that kind, such as `plate`. | any word; of any kind when omitted | of any kind | — | no |
<!-- options:end -->

##### Resolution

Per property, the first that applies:
1. the element's own options;
2. its `style:` (for `\format` and `\block`, their subject), through its `base:` chain;
3. its matching `for:` styles, the most specific first, then its [built-in look](#built-in-looks);
4. for text, paragraph and composition properties: the nearest enclosing element that sets it, up to
   the document style ([\document](#document)), by [the inheritance rule](#the-inheritance-rule);
5. the default.

A record that merges by name (an inset, corner, stroke, wrap gap, shadow or glow) is laid over every
value under it in that order, each part from the first that writes it
([Records and lines](#12-rules)).

**Own options.** Step 1 admits any property on `\heading`, `\list`, `\item`, `\caption` and `\quote`
(`\heading(level: 1, align: center){…}`); on a `\cell` its paragraphs' text, paragraph and
composition properties (its `fill`, `stroke`, `corner` and `inset` being the cell's own box, and its
`span` the columns it spans); on `\link` and `\verb` text properties. Step 2's `style:` (on
`\heading`, `\link`, `\caption`, `\verb`, `\verbatim`, `\contents`, `\list` and `\item`) never ties
with a `for:` style.

##### The inheritance rule

Text, paragraph and composition properties that steps 1 to 3 leave unset come from the nearest
enclosing element that sets them: a `\block`, an item, a quote, a cell or a Lua-made block passes
all three to everything inside it, a table's cells included, as a `\format` or an `\emph` passes its
text properties; the document style is the root. A style applied by `\format(name)` or
`\block(name)` reaches a nested element (a `\heading`, an `\emph`, a `\table`) only this way, so
that element's own `for:` styles still win: `\block(small){\table{…}}` sets the table's cells in
`small`'s size and leading unless a `\style(for: \table, …)` sets them. Every paragraph property
inherits except those of its element alone: `first-line-style`, a list's `marker`, `indent-next`
and the paragraph box. `\document`, the root, takes none of them: as its option each is unknown
(3018), and one its `style:` sets is warned of ([What a style applies](#what-a-style-applies)). An
item's and a quote's indents are added to the ones they stand in ([Indents](#indents)). Visual
properties never inherit. A table's start and end indents, its own or inherited (a list item's among
them), place the table in its measure, and its cells' paragraphs measure from the cell's inset.

##### Relative values

`em` and percentages of the font size inherit as written and resolve against the receiving element's
own font size: `space-after: 0.5em` inherited by a 24pt heading is 12pt. A paragraph's own font size
is that of the block, heading, item, cell or text it stands in, never of a `\format` inside it: a
larger first word moves no indent and no list marker. In `font-size` itself they resolve against the
parent's size. Where nothing has a font size, `em` is refused.

`leading` alone follows the text on the line: an em of it, the default 1.2em among them, is one of
the line's largest text. In a paragraph at 12pt a line holding one word at 40pt is 48pt high and
every other line 14.4pt; with all its text set at 8pt, its lines are 9.6pt. A line without text
takes the paragraph's own font size. Superscripts and subscripts, note marks, drop caps, objects and
maths do not count, and small capitals count at their text's size. An absolute `leading` is one
distance for every line, whatever its text. Under either, a line grows for content taller than its
leading.

##### Frames

A frame's `style:` is its object style, and a frame never passes text properties to its text, so
text never changes when it moves to another frame. A text owner (`\paginate`, `\story`, a frame with
its own text) names the style its text starts in with `text-style: name`, as if wrapped in
`\block(name){…}`, and its footnote area with `footnote-rule:` and `footnote-space:`
([Notes](#notes)); a frame a story runs through takes none of the three.

##### Object styles

The `style:` of a frame, a drawn shape, a group, and in a page's or an artwork's tree an image and
an artwork's use names its object style; `for: \frame` (likewise a drawn shape, `\group`, `\image`)
styles every one. Per property an object takes its own option, then its `style:` chain, then its
`for:` styles, a record merging by name with each one under it; one built on another refines it,
and two others setting one property on one object are refused at the object (3169). An object style holds the properties whose
rows say "its object style" (an image's and a use's only ones are the wrap options), each value
refused at the style's value where the object reads it. A styled wrap applies as its rows say; the
object's own `wrap: none` turns it off. An image or use written in text
(`\image("star.png", style: marker)`) and a figure name an object style too, whose wrap wraps
nothing there; a figure's style gives its counter options before the `for: \figure` styles'. A
library's style gives an object every object property it has, read in the library's names, below
the object's own option. A library refuses at the style's name a stroke by edges on anything but a
rectangle and `fill` on a line, and refuses itself for a value no object could take
(`columns: 0`). Not implemented: `for:` an artwork's name, and a frame's `vertical-align`,
`first-baseline` and column rules from a style. <!-- refused 3018: \style(for: \frame, vertical-align: center) -->

##### Built-in looks

Each native element's look is a built-in style below every declared one (resolution step 3),
filling only what its own options and styles leave unset, property by property: writing one leaves
the others as they are. These are all of them; every other property comes from the text the element
stands in.

| Element | Built-in look | Set otherwise by |
| --- | --- | --- |
| `\heading` | bold; a size of 3/2, 5/4 and 11/10 times the inherited size at levels 1–3 and that size below; `keep-with-next: 1`; `first-indent: 0pt`; `balance-lines: true`; 12pt space before, 6pt after | `for: \heading`, `for: \heading(level: n)`, its `style:` or own options |
| `\emph` | `italic: toggle`: italic in upright text, upright in italic text | `for: \emph`, a `\format` or style around it |
| `\strong` | `font-weight: 700` | `for: \strong`, a `\format` or style around it |
| `\quote` | its paragraphs indented by 0.25in at both sides (`start-indent`, `end-indent`) | `for: \quote`, its `style:`; `end-indent: 0pt` ends its lines where the text round it ends |
| `\title`, `\author` | centred (`align: center`); a title at twice the inherited size (`font-size: 2em`) with 12pt after it, an author with 4pt after it; 24pt after the last of the titles and authors written one after another | `for: \title`, `for: \author`, its `style:` or own options; a `space-after` written replaces its 24pt too |
| `\list`, `\item` | each level 0.25in further in (`start-indent`); the markers `•`, `–`, `•` at nesting depths 1 to 3 of a bulleted list and the labels `1.`, `(a)`, `i.` (`"{n}."`, `"({n:a})"`, `"{n:i}."`) of a numbered one, deeper levels repeating the three; `marker-gap: 0.5em` | `marker` and `numbering` in `for: \list`, `for: \list(kind: …, level: …)`, `for: \item` (before all its list's), the list's or item's `style:` |
| `\caption` | its element's label and `label-separator: ". "` before its text ("Figure 3. …"); one line of it sits as its figure or table does ([figures](#figure-caption)); 6pt of space to its picture or rows and 12pt after it when it stands below them, 6pt before it when above | `for: \caption`, its `style:` or own options, for the text and the separator |
| `\footnote` | its text at 0.85 of the inherited size (`font-size: 0.85em`); its mark raised as a prose superscript; the footnote area at `footnote-space:` and `footnote-rule:`'s defaults; its label hanging in a 0.25in step | `for: \footnote` and its `style:` for the note's text, `mark-style:`; the area by `footnote-rule:` and `footnote-space:` on its text owner or `\document` |
| `\endnote` | its text at 0.85 of the inherited size; its mark raised as a prose superscript; its label hanging in a 0.25in step | `for: \endnote`, `mark-style:` |
| `\equation` | display maths centred in its column; its number at the column's end, centred on the equation; 6pt before, 12pt after | `for: \equation`, its `style:`, its `align` |
| `\verb` | the release's code face, JetBrains Mono, at 0.85 of the inherited size, its contextual alternates off (`-calt` among the `features` around it), so `!=` and `->` show as typed | `for: \verb`, its `style:`: `font-family`, `font-size: 1em`, `features: ["calt"]` |
| `\verbatim` | as `\verb`; never justified, hyphenated, expanded, tracked or protruded | `for: \verbatim`, its `style:`, for its face, size and other properties |
| `\contents` | its page numbers at the line's end after dots (`tab-stops: (at: end, align: end, leader: ". ")`); each entry 0.25in further in (`start-indent`) for every level below the first it lists; `space-before: 0pt`, `space-after: 2pt` | `for: \contents`, `for: \contents(level: n)`, its `style:`: `tab-stops: (at: end, align: end)` for no dots, `start-indent: 0pt` for a flat list; `page-numbers: false` |
| `\table` | a 1pt black line along its top and its bottom edge (`stroke`); beside an edge that draws a line or a fill, its own, its row's or a cell's, or at its bottom its `alternate-fill` whichever row it ends with, text 6pt off it, or the `space-after` in force there below it where that is more, its caption at its own spaces | its `stroke`, its `style:`, `for: \table`, edge by edge (`stroke: (bottom: none)`); `stroke: none`, which is all a table used for layout writes; an edge that draws nothing adds no space; its [`space-before` and `space-after`](#tables) |
| A header row | bold; a 0.5pt black line below the last one (`stroke`) | `font-weight` and `stroke` in the table's `header-style`, the row's `style:` or `for: \row`, the row's own `stroke`, edge by edge |
| `\table`, `\cell` | each cell inset 2pt above and below and 4pt at the sides | the table's `cell-inset`, side by side; a cell's `inset`, its own or `for: \cell`'s, whose record keeps the table's on a side it leaves out |
| A paragraph box with a fill or a stroke | an `inset` of 4pt: every edge with a fill, else each edge its stroke draws, so a heading with a line under it keeps its place at the sides | its `inset`, edge by edge; `inset: 0pt` |
| A header or a footer | centred at 0.85 of the document's text size (`font-size: 0.85em`); a paragraph with a tab starts at the start edge, with a centring stop in the middle and an end stop at the end | `for: \header`, `for: \footer`: `align`, `tab-stops`, any text or paragraph property |
| A margin note | one `gutter` of its text area or frame (4mm unless written) from the text | that `gutter` |

A line written for a whole box replaces its edges' lines: a table's `stroke: rust` or `stroke: (width:
2pt)` draws all four edges. A record of sides or edges replaces only those it names, and the others
keep the built-in look: `cell-inset: (top: 6pt)` leaves the other three insets as they are, and
`stroke: (left: rust)` a table's lines above and below. A frame has no built-in inset and no lines.

Counters' default labels are listed under [Numbered elements](#8-writing-details) in §8.

##### Justification

`word-spacing`, `glyph-scaling` and `letter-spacing` are ranges whose parts merge by name, so
writing one never changes another, and a merged range keeps min ≤ desired ≤ max. Every line,
justified or not, is set at the desired values; a justified line adjusts between min and max,
glyph scaling first, then word spacing, then letter spacing, and is measured against all three
([TEXT_COMPOSITION](TEXT_COMPOSITION.md#justification-ranges)). `letter-spacing` and
`glyph-scaling` are off at their defaults. The ranges are a paragraph's tolerance: a justified line
needing more than twice their stretch, a ragged line leaving more than twice its rag zone empty
(`hyphenate-zone`, else a quarter of the measure) or a line that overflows is set all the same,
with a warning at that line ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#tolerance-passes)),
and such a paragraph spreads what it cannot fill over several loose lines rather than leave one
nearly empty ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#integer-scoring)).

`center-justify` centres each line the justification leaves unjustified (the last, and each before
a `\newline`), and `end-justify` sets it at the end. `full-justify` justifies those lines too, so the line search chooses breaks that let
the last line fill the measure; one the ranges cannot fill takes what they allow and stays at the
start ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#justified-last-lines)). `direction` is
inherited as `align` is; unwritten, a paragraph reads as its first strong letter does
([TEXT_COMPOSITION](TEXT_COMPOSITION.md#writing-direction)), and `start` and `end` follow it.
`protrusion` hangs punctuation, hyphens, quotes and the edges of letters such as A, T, V, W and Y
into the margin, as InDesign's optical margin alignment does: by the font's own amounts where it
carries them (its OpenType `lfbd` and `rtbd`), otherwise by microtype's. A line set to its end hangs
at its end, and a centred line at both edges, its optical width centred
([TEXT_COMPOSITION](TEXT_COMPOSITION.md#optical-margin-alignment)). A list's marker does not hang:
it ends `marker-gap` before its item's text. `protrusion-amounts` is a
list of entries that set those amounts for the characters they list, before the font's and
microtype's, as `protrusion-amounts: [(characters: ".,", right: 70%), (characters: "“‘", left:
50%)]`: each entry's `left` and `right` are Ratios of the character's advance from 0% to 100% to
0.1%, written one or both, and a side it leaves out keeps the font's or microtype's amount. A later
entry wins for a character both list; the list applies only where `protrusion` is on, and a
style's list replaces its base's whole.

`balance-lines: true` sets a ragged paragraph at the fewest lines its text needs, and among those
the most even ones, as CSS `text-wrap: balance` does: its last line is measured as its other lines
are, so a two-line heading breaks near its middle instead of leaving one word on its second line.
It evens lines by moving whole words, and hyphenates a word only where that saves a line. A
one-line paragraph is unchanged, and a justified one ignores it. A heading's built-in look sets
it; `\style(for: \heading, balance-lines: false)` turns it off.

##### Hyphenation

A text's `language` serves hyphenation and locale shaping only. Its tag finds patterns whole first,
then with its last subtag dropped, without regard to case (`de-1901` the traditional German
spelling, `en` American English, `en-GB` British;
[TEXT_COMPOSITION](TEXT_COMPOSITION.md#language-tags) lists the release's languages). Text in a
paragraph with `hyphenate: true` whose language finds no patterns is set without automatic hyphens
and warned of at each run of it in a paragraph; `\-` still breaks it. Text whose patterns the host
cannot supply yet (the browser offline before it first fetched them) is set so too, with its own
warning, and is hyphenated once they arrive.

**Hyphenation rules.** Where a paragraph hyphenates automatically, the `hyphenate-…` properties
narrow where a word may break; they change no authored `\-`. `hyphenate-capitalized: false` keeps
whole every word whose first letter is a capital, Unicode Lu or Lt (`É`, `Ω`, `Ж`, `ǅ`). An automatic hyphen
that would lengthen a run past `hyphenate-limit` is not a break the line search takes; a line
ending at an authored `\-` counts in the run, and any other line ending (a `\newline` and the
paragraph's end included) ends it. `hyphenate-zone` applies at every alignment, only where the word
has a break before it on its line, the empty part being the line's measure less its natural width
before justification; the word moves whole to the next line or breaks on a line with more room.

**Across columns and pages.** `hyphenate-across: false` keeps every automatic hyphen from ending a
column, frame or page: the paragraph is set again without that hyphen, so the word that would
break there stands whole on one side. `hyphenate-across: spread` keeps them only from a page turn,
the end of a page whose next page is not its facing page (with a binding, a right page; without
one, every page), so a word may still run from a left page onto the right page beside it. `true`,
the default, allows them everywhere. It never bars an authored `\-`. Where the lines cannot be set
otherwise within the paragraph's tolerance, or would then split with fewer on a side than its
orphans and widows ask, the hyphen stays. Balanced columns and a footnote's own lines are set from
lines already chosen, so a hyphen may end a column there.

`\document(hyphenate-exceptions: (en-us: ["tide-way", "Constantinople"]))` gives a language's words
their only breaks: each word, matched without regard to case, breaks at its hyphens and nowhere
else, before the patterns are asked, and still under the rules above. A language without patterns
takes no exceptions; they change no other language.

##### Breaks and sides

`break-before` starts the element it is set for: the first paragraph in a `\block`, a list, a quote
or a figure takes it, and what follows in the element goes on below. Where elements within one
another set it, the innermost says. A table starts as its first row does, with the `\break` before
it or the `break-before` of what stands round it; one in its rows or cells does nothing. Set for a
paginate or the document it starts every paragraph no element sets it for.

`break-before: left` or `right`, or a [`\break`](#space-newline-tab-nobreak-blankline-break) of
that kind before it, starts the paragraph on the next left or right page, after one blank page where
the next page is of the other side; a side needs a binding, which gives pages sides
([\document](#document)). A break the current position already satisfies does nothing. A blank page
a side break inserts belongs to its paginate and counts in numbering, but carries no decorations,
holds no column rule and warns of nothing ([PUBLISHING](PUBLISHING.md#spreads-sides-and-numbering)).
`first` is where a paginate or a `break-before` starts a page: a page that a
[`\break`](#space-newline-tab-nobreak-blankline-break) of kind `page`, `left` or `right` opens, as
Ctrl+Enter writes, takes `left`, `right` or `rest` decorations like any page. A break ends a
`keep-with-next` chain: the paragraph before it keeps nothing with it and stays where it ends. A break before a list item takes the item's marker with it.

`space-before` is dropped at the top of a column, frame or page, except after an explicit page
start (`break-before: page`, `left` or `right`, and the top of a paginate's first page), so chapter
openers keep their space; a paragraph box's top inset is inside the box and stays. No spacing
crosses a column's end: what does not fit is cut, and the next paragraph starts at the next
column's top ([PUBLISHING](PUBLISHING.md#paragraph-flow)).

##### Keeps

A chain of `keep-with-next` paragraphs moves on as one. With `keep-together: true` a paragraph
that does not fit where it stands opens the next column, and one longer than its column, already at
a column's top, breaks there as any paragraph does (InDesign's Keep Lines Together). `orphans` and
`widows` are the fewest lines before and after a split: 2 unless written, so no paragraph leaves
one line alone at a column's foot or top; 0 and 1 leave it unrestricted. A paragraph that would
leave too few lines at a column's foot opens the next column; one that would leave too few at the
next column's top takes them from the column before, which ends early, and opens the next column
only where that column could not spare them, as Word, InDesign and TeX do: it spares none of a drop
cap's lines, nor of those a heading above them keeps. Where a column, frame
or path holds fewer lines than the rule asks, the rule does not apply there, nor to the lines that
follow it, and a group already at a column's top that moving would set no better stays: orphans and
widows never empty a small frame or set text overset. An explanation names the keep that moved a
paragraph.

No text is left out for want of room. What no column from there on has room for stands at the top of
one all the same, a problem there (3091). A line taller than every column runs over its column's
foot, the text after it going on in the next. A keep that asks for more than any column gives way:
a chain of `keep-with-next` goes on in the next column where one ends, as if that keep were not
written, and so do a drop cap's lines and what a table keeps together ([Breaking](#tables)). Where a
column further on is tall enough, the text goes on to it.

##### The paragraph box

A paragraph's box is set on its style or as a `\block`'s own options: the block's own over its
style, over its `for:` styles, each record merging with the ones under it
([Records and lines](#12-rules)). It never inherits, and a `\block` with
a box draws one box round every paragraph inside it; adjacent paragraphs with the same box share
one, so a callout or sidebar in flowing text is a style
([PUBLISHING](PUBLISHING.md#the-paragraph-box)). A `box-width` length is measured from the column's
start edge (its right one in a right-to-left paragraph).

##### Tab stops and lists

`tab-stops: [40mm, (at: end, align: end, leader: ". ")]` lists a paragraph's stops, each a position
or a record of `at`, `align` and `leader`; `tab-size` spaces the default stops ([Tabs](#tabs)).
**Lists.** A list item's marker hangs in the item's indent ([\list](#list-item)).

##### OpenType

The OpenType properties ask the face for its alternate glyphs. Each sets only its own features over
what it inherits, so `\format(caps: small)` inside an oldstyle paragraph keeps the oldstyle figures.
A face without a feature shapes as before, except for small capitals: where the face has no `smcp`
(or `c2sc` for capitals under `all-small`) for a letter, it is synthesized, as InDesign does, as
the letter's capital at 7/10 of its size. `caps: all` sets every letter as its capital (Unicode's
one-to-one uppercase mapping, so `ß` and ligature characters stay as written) at its own size;
`caps: none` sets the letters as written inside any of them; the
source, search and copied text keep the letters as written. `kerning: optical` spaces each pair of
neighbouring letters of a left-to-right run from their outlines, the same on every platform
([TEXT_COMPOSITION](TEXT_COMPOSITION.md#optical-kerning)).

`stylistic-sets: [1, 3]` takes numbers 1 to 20. `features: ["zero", "-calt"]` lists any other
OpenType feature: each a four-character tag (printable ASCII, no space, case kept) turning it on,
or `-` and the tag turning it off, with no values. A nearer `features` or `stylistic-sets` replaces
the whole inherited list, and `[]` is none; shaping applies the list after the named properties'
features. A tag a property sets (`liga`, `clig`, `dlig`, `kern`, `smcp`, `c2sc`, `lnum`, `onum`,
`pnum`, `tnum`, `frac`, `ordn`, `swsh`, `ss01`…`ss20`) or a prose script sets (`sups`, `subs`,
`sinf`) is refused. Lua's `doc.format` takes each as source spells it (`caps = 'small'`,
`stylistic_sets = {1, 3}`).

##### Tracking

`tracking` is kept exact and resolved against each run's own size, so `\format(font-size: 2em){…}`
inside tracked text spaces its letters twice as far. No spacing follows a word space, a tab, a drop
cap's letters or a line's last cluster, so a centred line stays centred. It stands between
typographic character units (CSS Text 3 §8), never inside a grapheme cluster (a base letter and its
marks, a conjunct, a required ligature), after the unit's last glyph cluster, on the left of a
right-to-left one. Tracked text takes no optional ligature (`liga`, `clig`, `dlig` and `hlig` are
off whatever is asked); required ligatures, contextual and joining forms and kerning stay. Tracking
is in every width line breaking measures, and justification never scales it
([TEXT_COMPOSITION](TEXT_COMPOSITION.md#fixed-tracking)). A change of tracking splits shaping runs,
so kerning does not cross it.

##### Character transforms

`baseline-shift`, `horizontal-scale`, `vertical-scale` and `slant` change how a run's glyphs stand,
as InDesign's character panel does. A baseline shift moves the lines drawn with the glyphs too and
adds to a prose script's own shift; `slant` is never an italic face. Only `horizontal-scale` changes
widths, so scaled text breaks, justifies and hyphenates on its scaled widths. No transform changes a
line's extents (leading follows the font size, as InDesign's does), so a tall or shifted glyph may
reach into the next line. A change of any splits shaping runs. Inline maths takes a baseline shift
and no scale or slant. A drop cap's letters take their text's transforms: a horizontal scale
narrows the cap and the indent its lines leave. A first line's style may set them
([TEXT_COMPOSITION](TEXT_COMPOSITION.md#character-transforms)).

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| A command has no option of this name | 3018 | a property no element has, in a style; `style:` on `\paginate` or `\story` |
| A value of another kind or out of range | 3035 | a property's value its row does not admit (a tracking outside -0.1em to 1em, a scale outside 1% to 1000%), at the value |
| `em` with nothing to resolve against | 3034 | an em or percentage where there is no font size |
| A style needs a name or `for:` | 3041 | a `\style` with neither |
| `for:` cannot select this | 3042 | a `for:` target outside **Matching**'s list, `\strike`, `\underline`, `\color`, `\format`, `\block` or `\align` among them |
| `for:` takes only identifying options | 3043 | any other option in the `for:` call |
| A `for:` level out of range | 3044 | a heading `level` outside 1 to 6 |
| A figure's style sets no text | 3058 | a `for: \figure` style setting text, paragraph or box properties other than `indent-next` and `align` |
| A first line's style sets what it cannot | 3087 | a `first-line-style` setting `language`, a text line, `overprint` or `text-stroke` |
| A style sets properties only | 3167 | a style setting an identifying or element-only option, at the option |
| Declarations share one namespace | 3168 | a style named like another declaration, at the later one |
| Two styles set one property | 3169 | two `for:` or object styles of one specificity and origin, neither built on the other, setting one property: at the element or object |
| No style has this name | 3170 | `style:`, `text-style:`, `\format(name)`, `\block(name)` or `base:` naming no style |
| A side break needs a binding | 3175 | `break-before: left` or `right` without `\document(binding:)` |
| Hyphenation exceptions' form | 3260 | an exception that is not letters with single hyphens between them, or listed twice |
| A hyphenation rule out of range | 3261 | a `hyphenate-…` rule of another kind or outside its range, at the value |
| A style applies nothing here | 3280 | at the style's name in the call, or a `for:` style's selector |
| A feature tag no property sets | 3312 | a `features` entry a property or prose script sets, an entry that is not a tag, a tag twice |
| A text owner's options on a story's frame | 3368 | `text-style:`, `footnote-rule:` or `footnote-space:` on a frame a story runs through |
| No column has room | 3091 | from there on, for a line, a table's row or an object, which runs over its column's foot, or for a `keep-with-next`, a drop cap's lines or what a table keeps together, which gives way: at that paragraph |
| A `base:` chain that circles | 3400 | at the `base:` closing the circle, which is left out |
| Text set beyond its tolerance | 4040 | warning, at the line |
| No hyphenation patterns for this language | 4041 | warning, at each run in a paragraph |
| Hyphenation patterns not yet supplied | 4042 | warning, until the host supplies them |
| A line wider than the space it has | 4043 | warning, at the line: it holds a word, formula or picture wider than its column, or than any space beside an object |
| No use of this style applies this property | 4047 | warning, at the property |
| No text uses this style | 4002 | warning, at a style no use reaches |

### \font

| Command | Options | Meaning |
| --- | --- | --- |
| `\font` | subject `family`, `file, index, font-weight, italic, font-width, sha256` | A font face, or every weight of a variable font. |

<!-- options: font -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `family` | The name that `font-family` selects the font by. | a String, the subject: the name `font-family` selects | required | — | no |
| `font-weight` | The weight of the file's letters: 400 is regular, 700 bold. | a whole number from 100 to 900, the face's weight, matched exactly by text's `font-weight`; omitted, 400 for a static face and every weight its axis covers for a variable one | the face's: 400 for a static face, its axis's weights for a variable one | — | no |
| `italic` | Whether the file's letters are italic. | a Boolean; false when omitted | `false` | — | no |
| `font-width` | The width of the file's letters, as a share of the normal width. | a Ratio from 1% to 1000% in tenths of a percent, as text's `font-width`: the face's width; omitted, 100% for a static face and every width its axis covers for a variable one | the face's: 100% for a static face, its axis's widths for a variable one | — | no |
| `file` | The font file, a file of the project. | a String: a relative project path ending in .ttf or .otf, or .ttc or .otc for a collection | required | the project | no |
| `sha256` | The file's checksum, so that a changed file is noticed instead of used. | a String of 64 lowercase hexadecimal digits, checked against the bytes of its file | unpinned: the bytes the file holds | — | no |
| `index` | Which font of a collection file to use, counted from 0. | a whole number from 0: the face of a collection its file holds, counting from 0; 0 for a single face's file | `0` | — | no |
<!-- options:end -->

`\font` declares one face of a family from a font file in the project; text selects it by
`font-family`, `font-weight`, `font-width` and `italic`.

```litryn
\font("House Serif", file: "fonts/HouseSerif-Regular.ttf")
\font("House Serif", file: "fonts/HouseSerif-Bold.ttf", font-weight: 700)
\document(font-family: "House Serif")
```

#### Exact behaviour

##### Fonts

`file:` locates the face by an image's rule. A document has as many faces as it declares, and a
family states each face once. A library's faces reach the documents using it.

**Variable fonts.** A variable face (TrueType `gvar` or CFF2) with a `wght` or `wdth` axis, declared
without that field, provides every whole weight (or every width in tenths of a percent) its axis
covers; a field written on it picks that one instance, and a field for an axis the face lacks is
only its label. Text is shaped, measured and drawn at exactly its instance, other axes at their
defaults, and output embeds that instance's outlines. When two faces of a family could serve, one
declaring exactly the weight and width asked wins over a variable face's range, else the first
declared.

The editor writes one `\font` per face of a font file it is given
([EDITOR_APP](EDITOR_APP.md#gui-controls)).

**Embedding.** A face's licence is its file's OpenType `OS/2` `fsType`, read as the least
restrictive permission it grants; output embeds a subset, so a face forbidding subsetting or
granting bitmaps only counts as restricted:

| `fsType` | Permission | PDF and SVG output | A written project |
| --- | --- | --- | --- |
| 0 | Installable | Admitted | Admitted |
| bit 3 | Editable | Admitted | Admitted |
| bit 2 | Preview and print | Admitted | Warning 4065 at the file: the project carries the font |
| bit 1 alone, or bit 8 or 9 | Restricted | Refused at the drawn face's `\font` (3360), exit 7, nothing written | Admitted |

Only faces drawn in the output are checked: a restricted face nothing is set in refuses nothing.

**A licence to embed is the person's.** Someone licensed to embed a restricted face may say so for
that file's exact bytes, by its SHA-256, never by its family name, and the face is then admitted
like an installable one. The decision is the host's, like evaluation trust, and never enters the
source, history or a project: `litryn compile --embedding-licensed SHA256` (repeatable; a digest
naming no restricted file the document declares warns), the publishing SDK's `embeddingLicensed`,
and the editor's export refusal ([EDITOR_APP](EDITOR_APP.md#operations)), which names this way
forward.

##### Selection

```litryn
\style(basic, font-family: "Source Serif 4")
\style(mixed, font-family: ["Source Serif 4", "Noto Serif Thai"])
```

Text's fonts are chosen per script run, one grapheme cluster at a time, a cluster never split
between families. Text is set whatever font it asks for: where the document has not the family, the
face or the character asked, the nearest there is stands in, and the place is a located
`missing font` ([Problems and their stand-ins](#problems-and-their-stand-ins)).

1. **The list, then the release fallback.** A cluster takes the first listed family with a face
   holding all its characters; when none has, the first family of the **release fallback** that
   does, else the release's default family. A listed family the document does not have (declared,
   the catalogue's or the default one) is passed over, and told at each `font-family` naming it,
   whether text uses it or not; text whose list names none there is takes the default family. Characters that show nothing by
   themselves (a variation selector, a joiner, a direction mark, a soft hyphen) choose no face and
   rule none out, so an emoji whose text form a face has is set in it.
2. **Common characters stay with their run.** A cluster of only Common and Inherited characters
   (spaces, punctuation, digits, combining marks) stays in the family of the cluster before it when
   that family holds it.
3. **Within the family, the face asked, else the nearest**: no synthetic bold or italic. The nearest
   is of the slant asked where the family has it, then of the nearest width, then of the nearest
   weight, of two as near the one further from normal (the heavier or wider, for normal itself).
   Text in the nearest face of a family its list names is told once for each such face and what was
   asked, at the first text set so. A family the list does not name, the release fallback's or the
   default one, gives what it has with no problem, and so does a family with no italic face to
   italic text in a script with no italic or oblique tradition (Arabic, Syriac, Thaana, N'Ko,
   Hebrew, Ethiopic, Devanagari, Bengali, Gurmukhi, Gujarati, Oriya, Tamil, Telugu, Kannada,
   Malayalam, Sinhala, Thai, Lao, Khmer, Myanmar, Tibetan, Javanese, Mongolian, Han, Hiragana,
   Katakana, Hangul, Bopomofo and Yi): it is set upright.
4. **Han text chooses by language.** Text in `ja`, `ko`, `zh-Hans` (also `zh`, `zh-CN`, `zh-SG`),
   `zh-Hant` (also `zh-TW`, `zh-MO`) or `zh-HK` takes the fallback CJK face of its region, and its
   characters their region's forms. Other text takes the Simplified Chinese face, and Han text among
   it is warned of, asking for a language.
5. **Line spacing is the paragraph's.** A face other than the list's first family's never makes a
   line taller.

A cluster no family holds is the missing-glyph box of the face its text asks for, one box whatever
it is made of (half an em wide in a face that gives the box no width), and is told where it stands,
those next to one another or parted by spaces alone together. There is no search of the system.
Colour emoji (which needs colour-font output) and vertical CJK are not implemented. <!-- refused 3421: \paginate(a){Smile 😀 here} --> <!-- refused 3035: \paginate(a){\block(direction: ttb){x}} -->

**The release fallback** is the release's Noto families, one per script (Noto Serif where the script
has one and Noto Sans otherwise; Noto Serif CJK for Han, kana, Hangul and Bopomofo, by region; and
Noto Sans Symbols and Symbols 2), each consulted only after the text's own list, in the order
`dependencies/fonts/fallback.json` lists them. It follows every list, the
built-in default's too, and its families may be named like the catalogue's. It is a separately
pinned font bundle (`dependencies/fonts/fallback.json`: each file's origin, size and digest, all
under the SIL Open Font License), read the first time the text needs a family (`litryn compile
--font-bundle`, by default the program's own); text whose face cannot be had is set as if the
release had no such family. Text only Lua computes is not seen: such text names its family. `litryn
compile` notes each fallback family it uses and the characters it sets, and a portable project
carries the faces.

**One rule on every host.** A document composes with the faces its `\font`s declare, in their order;
then with the release's default family, Tinos (the release's `dependencies/fonts/tinos`, which
`litryn compile --font-dir` may replace, a project's profile fonts or the editor's assets), which is
there whatever the document declares; then with the release's other faces it uses: each
[catalogue](#font-catalogue) family it names and each fallback family its text needs, in catalogue
order, then the maths face when it holds maths. These faces and their order decide face identities
in output; no earlier session or installed font takes part.

##### Font catalogue

The release carries a catalogue of families a document uses by name alone, with no `\font` and no
file:

| Kind | Families |
| --- | --- |
| Text | Source Serif 4, EB Garamond, Crimson Pro, Literata, Libertinus Serif |
| Sans | Source Sans 3, Inter, IBM Plex Sans |
| Mono | JetBrains Mono, IBM Plex Mono |
| Maths | Libertinus Math, Fira Math, Latin Modern Math (and STIX Two Math, the maths face) |

```litryn
\document(font-family: "EB Garamond")
\style(code, font-family: "JetBrains Mono")
```

A family is the catalogue's when the document names it exactly (bytes compared) in a literal
`font-family` or `math-font`, in any of its files or a library's styles, and declares no `\font` of
that name. A name only Lua computes is not seen: such a document declares the family. Each family
has its upstream release's faces (variable faces cover their weights) and no others: IBM Plex Mono
has 400 and 700, upright and italic, and a 500 in it is set in the 400, a `missing font`. A family's
files are read the first time a document names it (`litryn compile --font-catalogue`, by default
the program's own), each checked by digest: a missing or changed file refuses with exit 5, naming
the family and file. The catalogue holds only families whose licence permits
redistribution and embedding (the SIL Open Font License, and the GUST Font License for Latin Modern
Math); `litryn compile --json` lists each family's version and each face's digest, and
`dependencies/fonts/catalogue.json` records where each file came from. A portable project carries
the faces its document names, and the maths face when it holds maths
([PUBLISHING](PUBLISHING.md#source-first-project-bytes)).

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| No file at this path | 3002 | `file:` naming no project file |
| The file differs from its pin | 3003 | bytes differing from `sha256:` |
| A pin's form | 3414 | a `sha256:` that is not 64 hexadecimal digits `0` to `9` and `a` to `f` |
| A font's form | 3024 | no String family first, a field of another kind, or a family stating one face twice |
| A font's path | 3025 | a path leaving the project, or not ending in `.ttf`, `.otf`, `.ttc` or `.otc` |
| Not a usable font | 3028 | a file holding no OpenType face with outlines, or one cut short |
| Colour or bitmap glyphs | 3250 | a face with `COLR`, `SVG `, `sbix`, `CBDT` or `EBDT` glyphs |
| Off the variable axis | 3251 | a weight or width a variable face's axis does not reach |
| A face's weight out of range | 3252 | `font-weight:` not a whole number from 100 to 900 |
| A licence forbids embedding | 3360 | a restricted face drawn in PDF or SVG output, exit 7 |
| No such face in the file | 3361 | `index:` past a collection's last face, or not 0 on a single face's file |
| `missing font` | 3421 | a family the document has not, at each `font-family` naming it; a face its family has not, once, at the first text asking for it; characters no family holds, where they stand |
| Embedding for preview and print only | 4065 | warning, at a font file a written project carries |
| Han text names no region | 4067 | warning, where it stands |

## 7. Pages, spreads, decorations, layers, output

The page producers, `\paginate`, `\page`, `\spread` and `\include`, make the document's pages in
reading order; `\document` holds the defaults they share, and settings inherit downward, the nearest
winning per option ([§4](#4-the-two-models-and-how-they-meet)).

### Readable publications

The file root holds declarations only: `\document`, `\use`, `\include`, `\style`, `\let`, `\font`,
`\command`, `\artwork`, one `\lua` setup, `\story` and the page producers, one or more to a line.
Text and Content belong to a text owner (`\paginate`, `\story` or a frame with its own text) and are
refused at the root, at their own bytes, without running anything. Frames, images, drawn shapes and
groups are ordered children of a [page tree](PUBLISHING.md#the-page-tree) body (§5): a `\page`, also
one written in a paginate's text. [PUBLISHING](PUBLISHING.md) has the document model: continuation,
name resolution and source ownership.

| Problem | Code | When |
| --- | --- | --- |
| Text at the root has no owner | 3005 | root text |
| Content at the root has no owner | 3006 | a bare `{…}` at the root |
| A call at the root does nothing | 3007 | a call of a declared or an unknown command at the root |
| A built-in command with no place at the root | 3321 | `\heading`, `\frame` and any other that belongs elsewhere, at it, naming where (§12 "Bodies") |
| A command has no option of this name | 3018 | a field a declaration does not have |

### \document

| Command | Options | Meaning |
| --- | --- | --- |
| `\document` | `size, width, height, margin, bleed, slug, binding, first-page, columns, gutter, footnote-rule, footnote-space, numbering, decorations, header, footer, layers, default-layer, non-printing, style, reading-order, baseline-grid, baseline-grid-start, paper-color, cmyk-profile, hyphenate-exceptions, title, author, description, keywords, date`, the text, paragraph and composition properties that inherit | Document defaults for every page producer, the document's style (the root of text inheritance, built on `style:`), and the document's identity. Creates nothing. |

<!-- options: document -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `slug` | The room for printer's notes outside the bleed. | a nonnegative absolute Length, or a record of top, bottom, and left and right or inside and outside (LANGUAGE "Inside and outside"): every page's slug, each edge from the trim | `0in` | — | no |
| `paper-color` | The colour of the paper, shown in the editor and never printed. | a colour: the paper's, which the editor's preview paints under each page and the paint `paper` stands for; output never paints it | unset: white, never painted | — | no |
| `baseline-grid` | The distance between the lines that text can be set on across columns. | a positive absolute Length: the grid's increment, its lines from each frame's columns' top | no grid | — | no |
| `baseline-grid-start` | How far below the top of the columns the grid's first line is. | a nonnegative absolute Length: the first grid line's distance below the columns' top | `0pt` | — | no |
| `hyphenate-exceptions` | Words, by language, with a hyphen wherever they may be broken. | a record of languages, each a String or a list of them: words with a hyphen wherever each may break and nowhere else, single hyphens between letters, each listed once (3260) | `()` | — | no |
| `footnote-rule` | The short line above the footnotes. | none, a colour (the rule's paint) or a record of `paint` (a colour), `width` (a positive absolute Length), `length` (a positive absolute Length, or `column`, the notes' measure) and `gap` (a nonnegative absolute Length), merging by part with the defaults: the rule over each column's footnote area, `gap` above its first note | `(paint: black, width: 0.5pt, length: 30mm, gap: 4pt)` | — | no |
| `footnote-rule.paint` | The colour of the line above the footnotes. | a colour or a tint; also on `\paginate`, `\story`, `\frame` | `black` | — | no |
| `footnote-rule.width` | How thick the line above the footnotes is. | a positive absolute Length; also on `\paginate`, `\story`, `\frame` | `0.5pt` | — | no |
| `footnote-rule.length` | How long the line above the footnotes is. | a positive absolute Length, or column, as wide as the notes; also on `\paginate`, `\story`, `\frame` | `30mm` | — | no |
| `footnote-rule.gap` | The space between the line and the first footnote. | a nonnegative absolute Length; also on `\paginate`, `\story`, `\frame` | `4pt` | — | no |
| `footnote-space` | The space between the text and its footnotes. | a nonnegative absolute Length: the space between a column's text and its footnote area | `8pt` | — | no |
| `binding` | The side the pages are bound at, which makes them left and right pages. | none, left or right: the edge pages are bound at, which gives pages sides; none when omitted | `none` | — | no |
| `first-page` | Whether the first page is a right or a left one. | right or left: the side of a bound document's first page; right when omitted | `right` | — | no |
| `title` | The document's title, written into its PDF. | a String: the document's title, written into its PDF | the text of its `\title` | — | no |
| `author` | Who wrote the document, written into its PDF. | a String: who wrote the document, written into its PDF | the text of its `\author`s | — | no |
| `description` | What the document is about, written into its PDF. | a String: what the document is about, written into its PDF | none | — | no |
| `keywords` | Words to find the document by, written into its PDF. | a String, or a list of them: words to find the document by, written into its PDF | none | — | no |
| `date` | The document's date, which `\today` writes. | a String, a day as "2026-12-14": what `\today` writes | the day it is composed | — | no |
| `cmyk-profile` | The ICC profile of the printing that its CMYK colours are made for. | a String: a relative project path ending in .icc or .icm, the printing condition its CMYK colours are for | none: device CMYK | the project | no |
| `layers` | The document's layers, the lowest first. | a list of names, the lowest first: the layers its pages paint in; `default-layer` is required with them | one layer | — | no |
| `default-layer` | The layer of everything that names none. | one of its `layers`: the layer of what names none; required with `layers` | required with `layers` | — | no |
| `non-printing` | Layers that are laid out but never printed or exported. | one of its `layers`, or a list of them: laid out, and never printed | none | — | no |
| `reading-order` | The texts that are read first, in this order, for example by a screen reader. | a paginate's or story's id, or a list of them: the texts read first, in that order | page order | — | no |
| `style` | A style for the whole document, under the options written here. | a declared style's name: the style the document's own options are written over | none | — | no |
<!-- options:end -->

`\document` holds what the whole document shares: page defaults, its style, layers, reading order
and identity.

```litryn
\document(size: a5, binding: left, font-family: "EB Garamond", font-size: 11pt,
  leading: 14pt, title: "The Lower Reach")
```

#### Exact behaviour

##### Root configuration and values

A document needs no `\document`: without one every option takes its default, text in Tinos, then
the release fallback ([Selection](#selection)). At most one `\document` stands at the main file's
root: the first configures the document, and a later one is left out at its own bytes, the rest
composing as the first configures it. An option of the first in error is a problem at its value, as
a `\block`'s is, and is left out, the document composing with the rest: `layers` without
`default-layer` is left out at the option, and `columns: 0` at its value.

**The document style.** `\document` is the document's style, the root of the [inheritance
rule](#the-inheritance-rule): it takes every text, paragraph and composition property that inherits
directly. Every paginate and story starts from them, below its own `text-style:`. This includes
the text of headers, footers and artwork frames. `style:` bases the document on a
declared style, including a library’s (`\document(style: house.body, font-size: 11pt)`). Its
`columns`, `gutter` and `numbering` are its pages', as a frame's or an element's are its own.

**Page defaults.** `size`, `width`, `height`, `margin`, `bleed`, `columns`, `gutter`,
`numbering`, `decorations`, `header`, `footer`, `footnote-rule` and `footnote-space` are defaults
for every page producer and text owner ([\paginate](#paginate)), reaching each nearest first, records
merging by edge and decorations, headers and footers by key. `slug` is every page's, and `paper-color` the document's alone.

**Binding.** `binding: left` or `right` gives pages sides ([§4](#4-the-two-models-and-how-they-meet)
rule 7), and `first-page` sets the side of page 1.

<a id="inside-outside"></a>**Inside and outside.** `inside` is the edge at the spine and `outside` the
one away from it. Without a binding every page is read as a right-hand page of a left-bound document,
so `inside` is the left edge and `outside` the right. The rule is one for `margin`, `bleed`, `slug`,
`wrap-side`, `wrap-gap`, `anchor` and `align`; only a stroke's `position` means something else by the
two words, inside and outside the outline. `align: outside` and `inside` align each line at its own
page's outer or inner edge, including a paragraph continuing onto the other side. The physical
edge is independent of writing direction, as that of `align: left` and `right` is, on every page the
same; `start` and `end` follow the writing direction. Unnumbered equations, figures, captions
and anchored objects follow their page too. Each part of a table, including repeated headers
and footers, takes the edge on the page it reaches.

**Edges.** `margin`, `bleed`, `slug`, `wrap-gap`, `inset` and `cell-inset` take one length for every
edge, or a record of the edges that differ; the last two have no `inside` and `outside`.

<!-- options: an edge -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `top` | The length at the top edge. | a nonnegative absolute Length | what the option is there when it is left out | — | no |
| `right` | The length at the right edge. | a nonnegative absolute Length | what the option is there when it is left out | — | no |
| `bottom` | The length at the bottom edge. | a nonnegative absolute Length | what the option is there when it is left out | — | no |
| `left` | The length at the left edge. | a nonnegative absolute Length | what the option is there when it is left out | — | no |
| `inside` | The length at the edge towards the spine. | a nonnegative absolute Length, instead of `left` or `right` (LANGUAGE "Inside and outside") | what the option is there when it is left out | — | no |
| `outside` | The length at the edge away from the spine. | a nonnegative absolute Length, instead of `left` or `right` (LANGUAGE "Inside and outside") | what the option is there when it is left out | — | no |
<!-- options:end -->

With `protrusion: true`, the edge where punctuation can hang can change a line break.
When the page side is unknown, the first composition fits against a right page. If a line
lands on the other side, the next composition uses the page of each line's start in the
previous composition. When every line fits against the side it reaches, the breaks stand.
If a side still changes on the fourth composition, the fourth breaks stand and warning 4069
marks the first paragraph affected. Each line is placed at the edge of its actual page.

A numbered equation reserves the end for its number. In a bound paginate or a story threaded
through multiple frames, inside and outside are not implemented for numbered equations.
Problem 3432 marks the value and the default stands in.
<!-- refused 3432: \document(binding:left)\n\paginate(a){\equation(numbering:arabic,align:outside){x}} -->

In `margin`, `bleed` and `slug` a nearer edge replaces the edge
it maps to on that page. A record mixing `left` or `right` with `inside` or `outside` is refused. What
picks pages by their side still needs a binding: `left:` and `right:` in `decorations`, `header` and
`footer`, and `break-before: left` or `right`.

**Identity and output.** `title`, `author`, `description` and `keywords: […]` are written into its
PDF ([PUBLISHING](PUBLISHING.md#spreads-sides-and-numbering)); bookmarks come from headings and tags
from structure and `alt`, in reading order. `date: "2026-12-14"` is what [`\today`](#today)
prints. `cmyk-profile:` is embedded in the PDF
([OUTPUT](OUTPUT.md#print-colour)). `reading-order:` is
[§8](#numbering-logical-order-and-the-outline)'s, `hyphenate-exceptions:`
[Hyphenation](#hyphenation)'s, and the layers are [Layers and output](#layers-and-output)'s.

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| A command has no option of this name | 3018 | an option `\document` does not have, a property that never inherits among them |
| Decorations' keys | 3045 | `left:` or `right:` without a binding |
| A header's or footer's form | 3431 | a `header:` or `footer:` that is not text in braces, `none` or a record of them, or a key it cannot have: left out |
| Insets' form | 3052 | a margin, bleed or slug that is no length or edge record, or that mixes `inside`/`outside` with `left`/`right` |
| A CMYK profile's path | 3074 | `cmyk-profile:` leaving the project or not ending in `.icc` or `.icm` |
| `\document` belongs to the main file | 3125 | a `\document` in an included file |
| The document is configured once | 3317 | a second `\document`, left out |
| A story read twice | 3410 | a story listed twice in `reading-order:`: the option left out |

### \paginate

| Command | Options | Meaning |
| --- | --- | --- |
| `\paginate` | subject `id` (optional), `size, width, height, margin, bleed, columns, gutter, column-balance, column-rule, numbering, start, decorations, header, footer, layer, text-style, footnote-rule, footnote-space` | Auto-flowing text; generates as many pages as the text needs. |

<!-- options: paginate -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `width` | The width of the page. | a positive absolute Length; also on `\document` | `210mm` | — | the document |
| `height` | The height of the page. | a positive absolute Length; also on `\document` | `297mm` | — | the document |
| `size` | The page's paper size by name, in place of its width and height. | a named paper: a3, a4, a5, a6, b5, letter, legal or tabloid; also on `\document`, `\page` | `a4` | — | the document |
| `margin` | The space between the edges of the page and its text. | a nonnegative absolute Length for every edge, or a record of top, bottom, and left and right or inside and outside (LANGUAGE "Inside and outside"), the flow body can hold; also on `\document`, `\page` | 1in, or an eighth of the page's shorter side when that is less | — | the document |
| `bleed` | How far paint may reach past the edges of the page, to be cut off. | a nonnegative absolute Length, or a record of top, bottom, and left and right or inside and outside (LANGUAGE "Inside and outside"), each edge merged with the document's; also on `\document` | `0in` | — | the document |
| `gutter` | The space between two columns. | a nonnegative absolute Length; also on `\document` | `4mm` | — | the document |
| `column-balance` | Ends the last columns of the text at the same height. | a Boolean; false when omitted; true sets the last page's columns to an even height | `false` | — | no |
| `column-rule` | A line between the columns. | a line: a paint, a `\let` line's name or a record of `paint`, `width`, `dash` and `cap`, black and 1pt where not written, or none; drawn down the middle of each gutter of each page's text area, from its top to its bottom | `none` | — | no |
| `footnote-rule` | The short line above the footnotes. | none, a colour (the rule's paint) or a record of `paint` (a colour), `width` (a positive absolute Length), `length` (a positive absolute Length, or `column`, the notes' measure) and `gap` (a nonnegative absolute Length), merging by part with the document's: the rule over each column's footnote area, `gap` above its first note | `(paint: black, width: 0.5pt, length: 30mm, gap: 4pt)` | — | the document |
| `footnote-space` | The space between the text and its footnotes. | a nonnegative absolute Length: the space between a column's text and its footnote area | `8pt` | — | the document |
| `text-style` | The style its text starts in. | a declared style's name: the style its text starts in; also on `\story`, `\frame` | the document's style | — | no |
| `columns` | How many columns the text runs in. | a whole number, 1 or more; also on `\document` | `1` | — | the document |
| `numbering` | How page numbers are written, such as `roman` or "A-{n}". | a counter style's name, none, or a format with text only before the number, such as "A-{n}"; also on `\document`, `\page` | the document's, else `arabic` | — | its paginate, then the document |
| `start` | The number its first page counts as. | a whole number from 1: the number its first page counts as; also on `\page` | one more than the page before | — | no |
| `decorations` | Artworks drawn on every page, or on the first, left, right or other pages. | none, a declared artwork's name or use, a list of them, or a record of them by page: `first`, `left`, `right` and `rest`; also on `\document` | `none` | — | its paginate, then the document |
| `decorations.first` | Artworks drawn on the first page. | none, an artwork's name, a use of one, or a list of them; also on `\document` | as the page's side has it, else as `rest` | — | no |
| `decorations.left` | Artworks drawn on left pages. | none, an artwork's name, a use of one, or a list of them; also on `\document`, `\page` | as `rest` | — | no |
| `decorations.right` | Artworks drawn on right pages. | none, an artwork's name, a use of one, or a list of them; also on `\document`, `\page` | as `rest` | — | no |
| `decorations.rest` | Artworks drawn on every page no other part names. | none, an artwork's name, a use of one, or a list of them; also on `\document`, `\page` | none: an outer one's | — | no |
| `header` | The text above the text area of every page, or of the first, left, right or other pages. | text in braces, none, or a record of them by page: `first`, `left`, `right` and `rest`; also on `\document` | `none` | — | its paginate, then the document |
| `footer` | The text below the text area of every page, such as `{\page-number}`. | text in braces, none, or a record of them by page: `first`, `left`, `right` and `rest`; also on `\document` | `none` | — | its paginate, then the document |
| `header.first` | The text above the text area of the first page. | text in braces, or none; also on `\document` | as the page's side has it, else as `rest` | — | no |
| `header.left` | The text above the text area of a left page. | text in braces, or none; also on `\document`, `\page` | as `rest` | — | no |
| `header.right` | The text above the text area of a right page. | text in braces, or none; also on `\document`, `\page` | as `rest` | — | no |
| `header.rest` | The text above the text area of every page no other part names. | text in braces, or none; also on `\document`, `\page` | none: an outer one's | — | no |
| `footer.first` | The text below the text area of the first page. | text in braces, or none; also on `\document` | as the page's side has it, else as `rest` | — | no |
| `footer.left` | The text below the text area of a left page. | text in braces, or none; also on `\document`, `\page` | as `rest` | — | no |
| `footer.right` | The text below the text area of a right page. | text in braces, or none; also on `\document`, `\page` | as `rest` | — | no |
| `footer.rest` | The text below the text area of every page no other part names. | text in braces, or none; also on `\document`, `\page` | none: an outer one's | — | no |
<!-- options:end -->

`\paginate` is flowing text, making as many pages as its text needs
([§4](#4-the-two-models-and-how-they-meet)).

```litryn
\paginate(chapter-one, size: a5, columns: 2, decorations: folio, text-style: body){
\heading(level: 1){The Lower Reach}
The river widens below the weir.
}
```

#### Exact behaviour

**Paper.** `size:` names a paper, or `width:` and `height:` give it; `columns` is 1 or more. `bleed`
and the document's `slug` are insets beyond the trim, the slug page content area beyond the bleed.

**Decorations** are whole artworks painted on pages, InDesign's parent-page items. A list sets
every page: `decorations: folio` paints on each, and `decorations: none` on none. A record sets the
pages its keys name, `(first: […], left: […], right: […], rest: […])`, the most specific key set
winning for each page: `first`, then `left` or `right`, then `rest`. `first` is where a paginate or a
`break-before` starts a page, never a page a `\break` alone opens; `left` and `right` need a binding;
`rest` is every other page. A designed `\page` takes `left`, `right` and `rest`. Over the inherited
value a nearer list replaces every key and a nearer record only the keys it names, so `(rest: none)`
clears the other pages and keeps the first. An entry may be a use with inputs,
`[\header(tone: rust){Results}]`, and varies by page only through a field (`\page-number`,
`\ref(\heading(level: 1), show: title)`).

<a id="headers-and-footers"></a>**Headers and footers** are text in the margins: `footer: {\page-number}` prints a page number at the
foot of every page, and `header: {\ref(\heading(level: 1), show: title)}` a running head. `\document`,
`\paginate` and `\page` take `header:` and `footer:`, each inherited by itself, nearest first. The
value is text in braces, `none`, or a record of them by page with the keys and the precedence
`decorations` has, `header: (first: none, left: {\ref(\heading(level: 1), show: title)}, right: {Draft})`:
a nearer record replaces the keys it names, and nearer text or `none` every key. The text takes
[blocks](#where-blocks-stand) as well as inline text, page numbers, page counts and running heads.
For example, `footer: {\align(end){Page \page-number}}` aligns the whole paragraph.
Each header or footer has its own counters. The same list markers and heading numbers appear
on every copy. Repeated text sits outside reading order. Its headings neither advance the
document's counters nor enter its outline or running heads.
A header or footer has no next column, frame or page. A [break](#space-newline-tab-nobreak-blankline-break)
there is a problem at the command, even in a block or list. Its source stands in for it.
The [restrictions on notes](#footnote-endnote-endnotes) still apply.

- **Place.** As wide as the text area, `area: header` and `area: footer` ([Area](#5-visual-composition)): a third of
  the margin away from the text, growing towards the paper's edge. Text taller than the other two
  thirds is reported as overset and blocks output; it never moves the page's text.
- **Look.** Centred at 0.85 of the text's size. A line with a tab starts at the left, with a stop that
  centres text in the middle and one that ends it at the right: `footer: {Draft\tab\tab\page-number}`.
  `for: \header` and `for: \footer` set any text and paragraph property, so
  `\style(for: \footer, align: outside)` puts the number at the outer edge of bound pages.
- **Written out.** `footer: {Page \page-number}` is one more entry at the end of `decorations:`, an
  artwork holding `\frame(area: footer, text-style: foot){Page \page-number}` in that look, but wraps
  reach that frame. A number anywhere else on the page is such an artwork, named in `decorations:`;
  both print where both are written.

**Page numbering.** `numbering:` is a counter style, `none`, or a format with text only before the
number (`"A-{n}"`, `"{n:i}"`, `"{{A}}-{n}"` for `{A}-1`), exactly a PDF page label ([§8
Numbering](#numbering-logical-order-and-the-outline)); any other placeholder, or text after the number, is problem 3602 at those bytes, and
the page's inherited numbering stands in. `start:` starts the count again. Words such as "Page 3 of 12" belong in a footer. Every page counts, printed or not.
`layer:` and `text-style:` are as [Layers and output](#layers-and-output) and [Frames](#frames) say.

##### Column rules

`column-rule:` on a `\frame` or a `\paginate` is a line in each gutter
([PUBLISHING](PUBLISHING.md#paginate-and-page-order)), standing in bands of columns only: in each
band, beside two columns that both hold its lines, from the band's top to its last line's foot. A
spanning paragraph's band has none, so no rule crosses it, and an empty column has none beside it.
Tables keep their own.

##### Balanced columns

`column-balance: true` on a `\frame` or a `\paginate` sets the columns of the frame holding the
text's last line (a paginate's last page) to the least even height at which the ordinary flow,
each column cut to it, keeps every line in the frame, moves no line before it and splits as few
footnotes between the columns as any such height does. Only with nothing overset; the lines keep
their breaks, and the spacing rules, column breaks, a short paragraph's drop cap, `orphans`,
`widows` and `keep-with-next` hold at that height, each column's footnote area standing at its foot.
A frame's columns, balanced or not, share one measure. A frame of one column or not holding the last
line is unchanged, and the page count never changes ([PUBLISHING](PUBLISHING.md#paragraph-flow)).

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| Decorations' keys | 3045 | a key the owner cannot have, or `left:`/`right:` without a binding |
| A header's or footer's form | 3431 | a `header:` or `footer:` that is not text in braces, `none` or a record of them, or a key it cannot have: left out |
| A paper size | 3051 | an unknown `size:`, or one beside `width:` or `height:` |
| Insets' form | 3052 | a margin or bleed that is no length or edge record, or that mixes `inside`/`outside` with `left`/`right` |
| Page numbering's form | 3056 | a `numbering:` that is no counter style, `none` or page format, or a `start:` that is no whole number from 1 |

### \page

| Command | Options | Meaning |
| --- | --- | --- |
| `\page` | subject `id` (optional), `size, width, height, margin, bleed, numbering, start, decorations, header, footer` (`x, y` inside a free spread) | One designed page holding a visual tree. |

<!-- options: page -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `width` | The width of the page. | a positive absolute Length | `210mm` | — | its paginate, then the document |
| `height` | The height of the page. | a positive absolute Length | `297mm` | — | its paginate, then the document |
| `bleed` | How far paint may reach past the edges of the page, to be cut off. | a nonnegative absolute Length, or a record of top, bottom, and left and right or inside and outside (LANGUAGE "Inside and outside"), each edge merged with its paginate's and the document's; none on an edge shared with another page of its spread | `0in` | — | its paginate, then the document |
| `decorations` | Artworks drawn on the page, behind what it holds. | none, an artwork's name, a use of one, a list of them, or a record of them by page side: `left`, `right` and `rest` | its paginate's, else the document's | — | its paginate, then the document |
| `header` | The text above the page's text area. | text in braces, none, or a record of them by page side: `left`, `right` and `rest` | its paginate's, else the document's | — | its paginate, then the document |
| `footer` | The text below the page's text area, such as `{\page-number}`. | text in braces, none, or a record of them by page side: `left`, `right` and `rest` | its paginate's, else the document's | — | its paginate, then the document |
| `x` | How far right the page stands in a spread whose pages are placed freely. | a signed absolute Length: where the page stands in a `free` spread, and there alone; `y` with it | `0in` | — | no |
| `y` | How far down the page stands in a spread whose pages are placed freely. | a signed absolute Length: where the page stands in a `free` spread, and there alone; `x` with it | `0in` | — | no |
<!-- options:end -->

`\page` is one designed page: its body is a page tree of frames, images, shapes and groups, painted
in their order (§5).

```litryn
\page(cover, size: a5){
  \rectangle(area: bleed, fill: sand)
  \frame(x: 20mm, y: 30mm, width: 108mm){The Lower Reach}
}
```

#### Exact behaviour

A page takes its page settings as a paginate does, from the document, or from its paginate when
written in its text ([§4](#4-the-two-models-and-how-they-meet) rule 3). Its decorations
take `left`, `right` and `rest`; an inherited `first:` does not apply to it, and one written on it
is problem 3050. Its header and footer take the same keys (problem 3431), and `footer: none` leaves
the document's off a cover. An empty `\page` is one blank page. Inside a `free` spread it takes `x` and `y`.
In a story, a frame's text or an artwork, `\page` is not a command of the text.

### \spread

| Command | Options | Meaning |
| --- | --- | --- |
| `\spread` | `arrange` (`row`, `column`, `free`) | Two or more pages shown together, plus objects across them; any count, mixed sizes. |

<!-- options: spread -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `arrange` | Places the pages side by side, one below another, or each at its own `x` and `y`. | row, column or free: its pages side by side, one above another, or each at its own x and y; row when omitted | `row` | — | no |
<!-- options:end -->

`\spread` shows two or more pages together, gatefolds included, with objects across them.

```litryn
\spread{
  \page(left-page){}
  \page(right-page){}
  \image("estuary.jpg", x: 150mm, y: 40mm, width: 120mm)
}
```

#### Exact behaviour

The spread's visual children besides its pages are in spread coordinates (a photograph across the
spine). A spread paints layer by layer: for each declared layer, the pages' content of that layer
in page order, then the spread's own children of that layer; without layers, its children paint
above the pages. Where a spread starts is [§4](#4-the-two-models-and-how-they-meet) rule 3.

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| A spread's form | 3055 | fewer than two pages |
| A page's place out of a free spread | 3702 | `x` or `y` on a page that stands in no `\spread(arrange: free)`: at the option, which is left out |

### \story

| Command | Options | Meaning |
| --- | --- | --- |
| `\story` | subject `id`, `through` (required), `text-style, footnote-rule, footnote-space` | Finite text routed through named frames. |

<!-- options: story -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `footnote-rule` | The short line above the footnotes. | none, a colour (the rule's paint) or a record of `paint` (a colour), `width` (a positive absolute Length), `length` (a positive absolute Length, or `column`, the notes' measure) and `gap` (a nonnegative absolute Length), merging by part with the document's: the rule over each column's footnote area, `gap` above its first note | `(paint: black, width: 0.5pt, length: 30mm, gap: 4pt)` | — | the document |
| `footnote-space` | The space between the text and its footnotes. | a nonnegative absolute Length: the space between a column's text and its footnote area | `8pt` | — | the document |
| `through` | The frames the text runs through, in this order. | a frame's id, or a list of them: the frames the story runs through, in that order | required | — | no |
<!-- options:end -->

`\story` is text that runs through the frames its `through:` list names, in that order: InDesign's
threaded frames.

```litryn
\page{
  \frame(col-1, x: 20mm, y: 20mm, width: 80mm, height: 120mm)
  \frame(col-2, x: 110mm, y: 20mm, width: 80mm, height: 120mm)
}
\story(feature, through: [col-1, col-2], text-style: body){The river widens below the weir.}
```

#### Exact behaviour

Each frame has exactly one text owner ([§4](#4-the-two-models-and-how-they-meet) rule 4). A story no
frame reads places nothing: its text is reported unplaced
([PUBLISHING](PUBLISHING.md#the-root)). A story's frames are all printing or all non-printing; they
take none of its text owner's options ([Frames](#frames)).

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| A story names its frames | 3046 | a `\story` without `through:` |
| One text owner per frame | 3047 | a frame with more than one text owner |
| Printing and non-printing frames | 3065 | a story through frames on printing and non-printing layers, at the first that differs |
| A text owner's options on a story's frame | 3368 | `text-style:`, `footnote-rule:` or `footnote-space:` on a frame the story runs through |
| No frame of this id | 3406 | a `through:` entry naming no frame: that entry left out of its list |
| A frame listed again | 3407 | a frame a story's list names again, or another story's: the later listing left out |

### \use

| Command | Options | Meaning |
| --- | --- | --- |
| `\use` | subject `library`, `file, sha256` | A `.litryn` library; its names are qualified by it: `house.body`. |

<!-- options: use -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `library` | The library's name, written before the names it gives: `house.body`. | a name, the subject: what the library's own names are written after, `house.body` | required: the library's name | — | no |
| `file` | The library's file, a file of the project. | a String: a relative project path ending in .litryn | required | the project | no |
<!-- options:end -->

`\use` reads a `.litryn` library of declarations: styles, values, commands, artworks and fonts a
document uses by qualified name.

```litryn
\use(house, file: "styles/house.litryn")

\paginate(article){
\house.note(kind: "Finding"){Authored text inside a library command stays this document's.}
}
```

#### Exact behaviour

##### Project-local libraries

A `\use` stands at the root; its subject is a one-segment name the document chooses. `file:` is
relative to the project (the input's directory for `litryn compile`): `/`-separated ASCII segments
of letters, digits, `.`, `_` and `-`, ending in `.litryn`, with no `.` or `..` segment, leading `/`
or backslash, of any length. A document uses as many libraries as it declares; a library cannot
`\use` another.

**A library file is ordinary source admitting only declarations:** `\style`, `\let`, `\command`,
`\artwork`, one `\lua` of helpers and `\font`. Each file keeps its own source, and a location never
crosses files. A library stands without what is wrong in it, anything else at its root among that,
as a document does: each `\use` tells the first problem, with the library's line and column. A file
with a `\paginate`, `\page`, `\spread`, `\story` or `\include` at its root is a document's text and
no library: its `\use` is left out.

**Everything is qualified.** A library's style `body` is `house.body`, a value `gap` is
`house.gap`, and a command `note` is `\house.note{…}`; there is no unqualified access, so its names
never collide with the document's. A repeated qualifier or path is refused at the second `\use`,
and identical `\use` declarations (same qualifier, path and pin), as a book's files may repeat, are
one. Inside a library its own names are unqualified (`base: body`, its Lua's `stroke = 'rule'`).

**Its values and styles are the document's kinds.** A library's `\let` values are read qualified
wherever their kind is (`fill: house.rust`, `\house.edition`, `house.card.width`, `clip:
house.seal`). A library's spot ink is the document's ink of that name, with one fallback however
many files name it. Its styles serve as paragraph and object styles alike, each value read in the
library's own names and refused in its bytes. Its `for:` styles style the document's elements below
the document's own, notes' numbers and marks included; a document style may build on a library's
(`base: house.lead`).

**A library's artworks are the document's to use.** `\house.header(tone: rust){Results}` takes its
inputs in the document's names (`rust` there is the document's), and its body is read in the
library's (`fill: rust` inside it is `house.rust`, `\note` is `\house.note`, its Lua's
`doc.place{'dot'}` places the library's `dot`). Its text is edited in the library's source, and a
problem in it is located there, at its `\use`.

**Writable and immutable.** Without `sha256:` the library is a writable project source whose edits
reach every document using it at its next composition
([EDITOR_APP](EDITOR_APP.md#library-sessions)); with it, an immutable dependency refusing other
bytes at the `\use` on every host.

**Trust.** A library's Lua runs only under the document's grant (§9 "Trust"), each call in a fresh
state loading only its owner's setup, run only when one of its commands is reached.

A missing library, or one differing from its pin, is a problem at its `\use`, which is left out
("Problems and their stand-ins"). Text a library command generates is read-only; authored input its
Lua passes through `doc.forward`, as `\house.note`'s body, is edited directly in the document's own
source.

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| A library's path | 3001 | a path breaking the rule above |
| No file at this path | 3002 | a library missing from the project |
| The file differs from its pin | 3003 | bytes differing from `sha256:` |
| The library has problems | 3004 | what is wrong in the library's own bytes, a value in error in its styles among that, the first named; or a file that is no library |
| A colour's form | 3059 | the document's colour naming a library's spot ink with another fallback |
| Declarations share one namespace | 3168 | a `\use` named like another declaration, a `\let` value among them |
| A spot ink's two fallbacks | 3195 | a library's spot named like an earlier library's with another fallback, at its `\use` |
| A library cannot use another | 3004 | a `\use` in a library |
| One file under two names | 3409 | a library or path a `\use` already names: the later `\use` left out |
| A pin's form | 3414 | a `sha256:` that is not 64 hexadecimal digits `0` to `9` and `a` to `f` |

### \include

| Command | Options | Meaning |
| --- | --- | --- |
| `\include` | subject `file` | Splices another file's producers, root stories and declarations in place (§7). |

<!-- options: include -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `file` | The file to take in, a file of the project. | a String, the subject: a relative project path ending in .litryn | required | the project | no |
<!-- options:end -->

`\include` makes a book of several files, as InDesign's books are made of chapter files.

```litryn
\document(size: a6, title: "The Lower Reach")
\paginate(opening){\heading(level: 1){The Lower Reach} \contents(depth: 1)}

\include("chapters/one.litryn")
\include("chapters/two.litryn")
```

#### Exact behaviour

##### Books: included files

`\include("path")` takes one path by the [library rule](#project-local-libraries), no other option
and no body, and stands only at a file's root. An included file's producers stand where its
`\include` stands, so page numbers, counters, `\ref`, `\contents` and page references continue
across the files: the book composes to the same PDF bytes as the same text in one file.

**Each file keeps its own Source.** Every location stands in its own file's bytes, and the main
file alone is its session's Source and journal.

**Names.** Declarations share one namespace across the files and element ids another, as in one
file; a duplicate is refused in whichever file holds the later one. Trust is one grant for the
book, covering every included file and library, and asking for it names each file that holds Lua.
Any file may hold Lua, evaluated as the same text in the main file would be, and a command
declared in one file is called in any other; the book has one Lua state and at most one root `\lua`
setup.

**Nesting.** An included file may `\include` at its root in turn, files splicing depth first in
reading order. An `\include` that takes no file in, as one of a missing file, is left out and told,
and the rest of the book composes; one naming a file of its own chain names that chain
(`the main file > chapters/one.litryn > chapters/two.litryn > chapters/one.litryn`). A problem in
an included file is reported with that file's own path, line and column (`litryn compile` prints
`chapters/one.litryn:3:5: …`) and stands in as it would in one file, its syntax's too; the editor
locates it at the main file's `\include` leading to it.

A book is edited file by file: the main file's session edits the main file's own content, and an
included file is edited in its own session within its book
([EDITOR_APP](EDITOR_APP.md#lifecycle-and-project-files) "Books").

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| A second root `\lua` setup | 3008 | in whichever file of the book holds it |
| `\include`'s form | 3123 | a path breaking the rule, another option, a body, or not at the root |
| A file included twice | 3124 | the same file anywhere in the book, at the second `\include` |
| `\document` belongs to the main file | 3125 | a `\document` in an included file |
| An include cycle | 3126 | a file naming a file of its own chain |
| A book's depth | 3156 | an included file more than 16 includes below the main file |
| The main file no longer includes this file | 3157 | an included file's session whose main file dropped it; it alone refuses the document |

### Layers and output

- **Layers**: `\document(layers: [background, images, text, notes], default-layer: text)` declares
  their order, bottom first, as many as the document needs, and `default-layer` is required with
  them. A top-level child of a page may take `layer:` (usually a group), in the declared order;
  content without one is in the default
  layer at its source position, as is a paginate's text unless `\paginate(layer:)` says otherwise. A
  decoration's children are top-level children of the page, painted before its own content, each in
  its layer: an artwork painting on a layer holds a top-level `\group(layer: furniture){…}`.
  `\document(non-printing: notes)` names layers whose content lays out normally, wraps included,
  but is not painted in output, not tagged and cannot be a reference target
  ([PUBLISHING](PUBLISHING.md#layers)).
- **Export settings and the release are not language** (P10): PDF standard, compression, image
  downsampling, marks, bleed or slug included, page range, format and bookmark depth are editor or
  project settings, `litryn compile` flags or a preset file beside the document.
- **Trust and output**: output (export, compile) of a document whose Lua is not trusted is refused
  (§9 "Trust").

| Problem | Code | When |
| --- | --- | --- |
| A reference to a non-printing layer | 2003 | a `\ref` or `\link` to content on a non-printing layer |
| Document layers' form | 3054 | `layer:` on a nested object, an undeclared layer, layers without `default-layer:`, children out of the declared order, or `non-printing:` naming an undeclared layer or one twice |
| Printing and non-printing frames | 3065 | a story through frames on both |

## 8. Writing details

Text is written as paragraphs, formatted inline, and given structure by headings, quotes, lists,
links and references. Styles reach text by [the inheritance rule](#style): a style
`for: \heading(level: 2)` styles every level-2 heading.

- **Counters**: every numbered thing (pages, headings, figures, tables, equations, footnotes,
  numbered lists) takes the same options, `numbering`, `label-style`, `reset-at` and `start`, and
  a caption `label-separator`, as [Numbering, logical order and the
  outline](#numbering-logical-order-and-the-outline) states.
- **Numbered elements.** An element is numbered by default exactly when its number is part of
  how it is presented: a caption's label, a note's marker, a page's number, a numbered list's
  item labels. A heading or an equation is presented by its text alone, so it is numbered
  when its `numbering`, or its style's, says so. Every numbered element takes an `id` and is
  a `\ref` target, an item's and a note's too, and every one `\contents` lists can be left
  out of it with `contents: false`:

  | Element | Numbered by default | Default label | Listed by `\contents` |
  | --- | --- | --- | --- |
  | `\heading` | no | `"{n}"` at level 1, `"{1}.{n}"` at level 2, `"{1}.{2}.{n}"` at level 3, … | yes, unless `contents: false` |
  | `\figure` | yes | `"Figure {n}"`, `"Listing {n}"` for `kind: listing`, any other kind its name capitalised (`"Plate {n}"`) | `\contents(\figure)`, unless `contents: false` |
  | `\table` | yes | `"Table {n}"` | `\contents(\table)`, unless `contents: false` |
  | `\equation` | no | `"({n})"` | no |
  | `\footnote`, `\endnote` | yes | `"{n}"` | no |
  | `\item` in `\list(kind: numbered)` | yes | `"{n}."`, `"({n:a})"`, `"{n:i}."` at nesting depths 1 to 3, then again | no |
  | pages | yes | `"{n}"` | no |

  A list's kind says whether it is numbered ([Lists](#lists)). Equations, figures and tables are
  placed alike by `anchor`, `span` and `align` ([anchored objects](#anchored-objects)), centred by
  default; an equation, as a table, takes only `anchor: above`. A numbered equation's number stands
  at the end of its measure, so it takes `align: start` or `center`.

| Problem | Code | When |
| --- | --- | --- |
| Equation set at its end | 3345 | `align: end` on a numbered equation, at the value |

### Prose and formatting

A blank line separates paragraphs; a single line break is a space. Spaces and line breaks are shown
normalized and kept exactly as written ([EDITING](EDITING.md#whitespace-and-line-breaks)).
`\blankline` is an empty paragraph that stays, `\newline` a forced line break, `\space` an
explicit space and `\break` starts the next paragraph on a new page, column or frame
([text atoms](#space-newline-tab-nobreak-blankline-break)).

```litryn
\paginate(text){
A paragraph with \strong{strong text}, \emph{emphasis} and \strike{struck text}.

\format(font-size: 14pt){Larger text.}
}
```

**Text lines.** `underline`, `overline` and `strike` work alike in `\format`, a named style, a
library's style and generated Content, where Lua writes `true` or `'none'` (`doc.format{style = …}`
reaches a line of its own through a named style). `none` draws no line, whatever the text around it
or its style has. A line never changes glyphs or line breaks; it is
drawn per line of text ([OUTPUT](OUTPUT.md#strike-rules)), and a record where none is drawn merges
with the face's line in the text's colour. Its `width` and `offset` may be in `em`, of the size of
the text it is on, so one style fits every size: `underline: (width: 0.05em, offset: 0.15em)`. A
`text-stroke` goes along its edges too, unless it has a `width` of its own. A line's `dash` may name a `\let` list, a library's
(`dash: house.beat`) or a field (`dash: kit.dash`). **An underline and an overline skip ink**, as
browsers draw them, cut round every glyph whose outline, or whose stroke's outer edge, meets them
([TEXT_COMPOSITION](TEXT_COMPOSITION.md#underlines-and-overlines-skip-ink)), and a piece that
would be shorter than 0.15em, between two letters or at the line's own start or end, is left out; Han, Hiragana,
Katakana, Bopomofo and Hangul runs, a strike and a line bent onto a path are drawn whole.

**Colour, overprint and stroke.** Text's `color:` takes any colour value; Lua takes sRGB colours
(`color = '#1e3c5a'`, or `{r = 30, g = 60, b = 90}`) and a `\let` gradient's name (`color = 'tide'`). A gradient spans the box of the frame the text
stands in, each glyph filled with its part ([OUTPUT](OUTPUT.md#gradient-text)); a text line in a
gradient of its own spans the same frame, and one in the text's colour paints the text's gradient.
`overprint:` is inherited apart from the colour, so `\format(color: rust){…}` inside an overprinting
style keeps overprinting; text lines knock out whatever their text does; the screen shows no
overprint ([OUTPUT](OUTPUT.md#print-colour)). `text-stroke:`'s pen is its width on the page whatever
the glyph's scale or turn ([OUTPUT](OUTPUT.md#text-strokes)), and an `em` in that width is of the
text's own size. **It strokes the text's lines as well**, as SVG does: `underline: true`, `strike:
true`, `overline: true` and a line written without a `width` are drawn with the same pen along their
edges, in the stroke's colour, so a 0.6pt line under a 0.6pt stroke is 1.2pt thick. A line with a
`width` of its own is drawn exactly as written. Generated text, a drop cap and maths, its fraction
bars too, take a stroke as any text does, and a shadow, glow or feather over stroked text covers its stroke too.

**Escapes and braces** are §2's. A [discretionary hyphen](#space-newline-tab-nobreak-blankline-break),
`\-` or a raw U+00AD, shows at a line's end in the face of the word's left part, unless that is a
script or raised or lowered text, which keeps its own. Braces in text belong to a command's one
body ([FRONTEND](FRONTEND.md#prose-and-content)).

| Problem | Code | When |
| --- | --- | --- |
| Bare group | 22 | a brace group opening no command's body (`a {b} c`, `\strong{A}{B}`), which stands as its bytes |
| Line out of form | 3035 | a text line's or text-stroke's part it does not take, a `none` paint, a width not positive (`2pt - 0.1em` has a negative part), or a Boolean or gradient for `text-stroke`: at the property |
| Gradient stroke | 3309 | gradient text whose text-stroke has no paint of its own: at the stroke, else at the colour |

#### Blocks inside a paragraph

A blank line ends a paragraph, and so does a heading, `\block`, `\contents` or `\endnotes`. `\list`,
`\verbatim`, `\equation`, `\quote`, `\figure` and `\table` may stand inside a paragraph, among its
lines or within one, the same either way (P9); so may a written `\page` or `\spread`, which the
paragraph's text skips ([PUBLISHING](PUBLISHING.md#paginate-and-page-order)):

```litryn
\paginate(text){
The tide tables give three readings
\list{\item{high water,}\item{low water,}\item{the range.}}
and the harbour master posts them each morning.
}
```

The block is set where it is written and the paragraph goes on after it: the text after it, with no
blank line between, takes no first indent, space before, drop cap or first-line style, and the space
after comes at the paragraph's end. A block between blank lines stands alone. Text after a block in
an item, quote, note or `\block` goes on the same way.

`\heading`, `\block`, `\contents` and `\endnotes` never sit inside a paragraph: each ends the one
before it and starts a new one after it, wherever it is written; no blank line is needed.

In PDF tags the block is a sibling of the paragraph's text, and the text after it a paragraph marked
as continuing ([OUTPUT](OUTPUT.md#tagged-pdf-profile)). An object anchored off its line is no such
block: the text after it is a [paragraph of its own](#anchored-objects). Typing around a block is
[EDITOR_APP's](EDITOR_APP.md#structure-on-the-page).

#### Empty blocks

A `\heading`, `\block`, `\quote`, `\item`, `\caption`, `\cell`, `\footnote` or `\endnote`, and a
paginate's or story's text, whose body shows nothing (it is empty, or holds only spaces, line endings
and comments) is one empty line of its kind: as high, and as far from the text around it, as its
first letter makes it, so typing that letter moves nothing. It keeps what its kind gives it. An
empty heading takes its number and spacing, an empty item its marker, an empty caption its label,
and the caret stands after them on their line, where the letter will appear. A heading with no text
has no entry in `\contents`, the PDF's bookmarks or a running head, which have nothing to show for
it.

```litryn
\paginate(text){
\heading{}

The harbour master posts the readings each morning.
}
```

#### Where blocks stand

Block content (paragraphs, `\heading`, `\block`, `\quote`, `\list`, `\table`, `\figure`,
`\verbatim`, `\equation`, `\contents`, `\endnotes`) stands, by one rule (§12 "Bodies"), in a
paginate's or story's text, a frame's own text, [headers and footers](#headers-and-footers)
(including each page key), and the bodies of `\block`, `\quote`, `\item`,
`\cell`, `\footnote` and `\endnote`. A heading in an item, a cell or a note is set, numbered and
listed as any heading of its level, in reading order (a footnote's after its text, an endnote's
where `\endnotes` collects it):

```litryn
\list(kind: numbered){
\item{\heading(level: 2){Step one}
Do this first.}
}
```

The places refused, each with its reason:

| Problem | Code | When |
| --- | --- | --- |
| A command out of its place | 3321 | a block in inline text (the body of `\heading`, `\caption`, `\strong`, `\emph`, `\strike`, `\underline`, `\color`, `\format`, `\link` or `\nobreak`, text within one paragraph), a part outside its whole (`\item` outside `\list`), a note in a note, a `\page` or `\spread` inside part of a paragraph, and every other built-in command where §12 "Bodies" gives it no place: at the command, naming where it belongs |
| Root misused | 3005, 3006 | text or a group at the root: the root holds declarations (§2) |
| Artwork in itself | 3401 | an artwork using itself, directly or through others, at the artwork, which is left out |
| **Not implemented**: table in a table | 3321 | <!-- refused 3321: \paginate(a){\table{\row{\cell{\table{\row{a \| b}}} \| c}}} --> the paragraph search sets one level of rows |
| **Not implemented**: box in a box | 3301 | <!-- refused 3301: \paginate(a){\block(stroke: black){\block(stroke: black){x}}} --> a paragraph box in another box or in a cell turned a quarter, at its block: a box surrounds one upright measure |
| Note out of its area | 3090 | a break or span in a footnote, set without it: a note runs on from its column's area to the next |
| **Not implemented**: table in a footnote | 3418 | <!-- refused 3418: \paginate(a){x\footnote{\table{\row{a \| b}}}} --> its cells set as the note's paragraphs, one under another, each where its cell starts, without the table's rules and fills: a note's area sets its lines one under another |
| Split paragraph | 3083 | lanes in a turned table cell, set without them |
| Anchor site | 3305 | an object anchored at its column's `top` or `bottom` in a footnote, set at its anchor line |
| **Not implemented**: top or bottom in a cell | 3419 | <!-- refused 3419: \paginate(a){\table{\row{\cell{a\n\n\rectangle(width: 1in, height: 1in, fill: black, anchor: top)\n\nb} \| c}}} --> an object anchored at its column's `top` or `bottom` in a table's cell, set at its anchor line: a row's cells are set side by side from its top |

#### Scripts in prose

`^{…}` raises its text and `_{…}` lowers it (§12): `m^{3}`, `H_{2}O`, `2^{nd}`. A script is set once
for its whole text and each run's face, before lines are broken: in **the face's glyphs** when its
GSUB substitutes every character's nominal glyph (spaces and controls aside), `sups` for a
superscript and `subs`, else `sinf`, for a subscript, at the text's size and baseline; otherwise
**synthesized**, at 7/12 of the text's size, a superscript raised 1/3 of the text's size and a
subscript lowered 1/6, its underline and strike moving with it. A script never changes its line's
height. A PDF's text, running heads and contents entries read the plain characters (`H2O`). A script
in a script (`a^{b^{c}}`) is synthesized by the same fractions of the one holding it, to the nearest
size there is ("Values"); one more than 24 deep is set at the 24th's size. A script
holding another or inline maths is synthesized whole. A tab, an inline object or a drop cap in a script is set as around it.

### Inline and paragraph scope

[`\format`](#emph-strong-strike-underline-color-format) gives text within a paragraph its text
properties; [`\block`](#block-align) is the one paragraph scope. The body of `\strong`, `\emph`, `\strike`,
`\format`, `\underline`, `\color`, `\nobreak`, `\link`, `\heading`, `\caption` and a prose script is
inline text, one paragraph's (§12 "Bodies"): one not closed by a blank line is incomplete, its
closer missing at its paragraph's end ([problems and their
stand-ins](#problems-and-their-stand-ins)). One written with nothing in its braces, `\emph{}`,
`\strong{}`, `\strike{}`, `\underline{}`, `\color(…){}`, `\format(…){}`, `\nobreak{}` or
`\link(…){}`, formats nothing: warning 4600 at it, whose fix removes it, the output unchanged.
Spaces are not nothing (`\nobreak{ }` is the non-breaking space), and a block with nothing in its
braces is an [empty line of its kind](#empty-blocks).
Formatting across paragraphs is closed and opened again,
`\strong{A}⏎⏎\strong{B}`, or is a `\block`'s. A literal group (`\format(x)[[…]]`) is one text, so a
blank line there is data.

The paragraph properties below are set where any paragraph property is (§6).

#### Tabs

`\tab` starts the text after it at the next stop, measured from the line's content start (after any
indent): the `tab-stops`, as many as the line needs, then one every `tab-size`. A stop aligned
`end` ends the text after the tab, up to the next tab or the line's end, at it; `center` centres it
there; `left` and `right` put its left or right side there; `decimal` puts its first full stop there, a number without one ending there. `at: end`, last,
is the line's end: `tab-stops: [(at: end, align: end)]` sets a price at the right. A `leader` fills
the gap with whole repetitions of its text, in the tab's font, size and colour, on a grid of its
width from the line's content start, so successive lines' leaders line up. A leader is paint: the
tab keeps its width; a tab ending a line draws none and takes no advance, and a leader the font
cannot set is not drawn. A line may break after a tab. A tab typed into prose is a space
([EDITING](EDITING.md#normalization)); in `\verb` it shows as one space, in `\verbatim` it is a tab.
Right to left, stops measure from the right edge.

#### Indents

Indents are logical (right to left, the start is the right): `first-indent: 6mm` for a book's
paragraphs, `start-indent: 12mm, first-indent: -12mm` for a hanging indent. The first line has its
own measure, so a justified, centred or end-aligned first line aligns within its indents; a line
after a `\newline` or a column break is no first line. A list's marker stays at its item's start
indent. A paragraph with a drop cap takes no first indent.

An item's and a quote's start and end indents, their look's 0.25in or their own, are added to the
indent they stand in, whether a `\block`, the text or the document set it; so are an endnote's and
those of a `\contents`' entries. Any other element's take its place: in a text indented by 20mm the
items of a list stand at 20mm and 0.25in, those of a list in a `\block(start-indent: 0pt)` there at
0.25in. In an item or a quote a `\block`'s are measured from where the item's or the quote's own
text stands. A footnote's text is measured from its area's edges, a cell's from its inset.

The first paragraph of a text or of a footnote, and the paragraph directly after a heading, take no
first indent, as books set them, so `first-indent` on the document indents every other paragraph
and nothing more is written. `indent-next` decides what follows an element: false where the
paragraph directly after it takes no first indent, the default for `\heading`; true elsewhere.
`\heading`, `\block`, `\quote`, `\list`, `\figure`, `\table`, `\equation`, `\verbatim` and
`\contents` take it, as an option of their own, in their style or in a `for:` style; it is never
inherited, and anywhere else it is a located problem that stands in for the option.

```litryn
\document(first-indent: 1.5em)
\style(scene-break, align: center, first-indent: 0pt, indent-next: false)
\paginate(text){
\heading{The harbour}

High water came at noon.

\block(scene-break){* * *}

The boats went out.
}
```

Only a positive first indent goes: a hanging indent stays, and a first indent the paragraph's own
`\block` writes applies. "Directly after" passes over figures, notes and anchored objects between
them; text going on after a block in the same paragraph is no new paragraph, nor is a line after a
page or column break.

#### Drop caps

`drop-cap: 3` sets a paragraph's first letter three lines deep; `drop-cap-letters` stops before a
space, tab, line break or anything not text, leading spaces passed over. The cap's cap height, in
its own face, runs from the text's cap height on the first line to the baseline N - 1 lines below, a
line as high as one of the text it opens (its leading, or its font where that reaches further); a
face without an OS/2 cap height counts 0.7 em. The cap stands at the start edge on that baseline,
whatever the alignment; lines 2 to N start after its advance, and its fonts never make a line
taller. A paragraph shorter than its cap still takes N lines, and the cap's lines never split across
a column, frame or page. The cap letters stay ordinary text; no line breaks inside the cap or its
word's discretionary breaks, and they take no glyph scaling, letter spacing or protrusion. Right to
left, the cap stands at the right.

#### Split paragraphs

`split: 2` sets a paragraph's lines in two lanes side by side in its column, and `split: none` one
that inherits a split in its column's width; a frame's gutter never applies. The lanes share the narrowest column of the paragraph's thread less the gutters, so its
breaks do not depend on where it stands. The lines fill the lanes in order to the least height
holding them all (its band), and the next paragraph starts below it. One that does not fit fills its
lanes to the column's end and goes on, split again, at the next column's top. A lane is no column
break: `orphans`, `widows`, `keep-with-next` and `break-before` apply as to any paragraph, and the
space before and after stand above and below the band. A paragraph box paints the band's height in
each column; each line's box is its lane. Right to left, the first lane is at the right. An item may
be split, its marker beside the first lane's first line, and so may a heading; in an upright table
cell the lanes share the cell's width and the row is as deep as their band. A paragraph that cannot
take lanes is set plain, the problem marked at its text.

#### Spanning paragraphs

`span: all` sets a paragraph across every column of its frame, `span: 2` across that many (all in a
frame of fewer) from the start edge, and `span: none` one that inherits a span in its own column. A
frame's text is set in bands, each the frame's columns or one
span region. A paragraph of another span closes the band holding it and starts one below: a band of
columns closes balanced, by `column-balance`'s rules, so the text reads down each column to the
span; consecutive paragraphs of one span share a band. A spanning paragraph keeps its space before
(no column top drops it) and after; the columns below a span drop space before at their tops. Each
spanning line is as wide as its span (the narrowest of the thread's frames) and goes on spanning in
the next frame. `keep-with-next` ends where the span changes. A frame's last band balances only by
`column-balance`; a span starting a page leaves the band above it closed on the page before. A table
without `span` stands in a band of columns, which closes unbalanced; one with it stands in a span
band, its caption with it, and spans on when it breaks. Headings may span; column rules (§5) stand
in bands of columns only. A paragraph that cannot span is set without it, the problem marked at its
text.

#### First-line styles

`first-line-style: opening` sets a paragraph's first line, as composition breaks it, in the style
`opening`, as CSS `::first-line` does, between the paragraph's text and the formatting inside, so an
`\emph` word stays italic and a relative size resolves against the first line's. The line is chosen
first fit: it ends at the last word end, up to the first `\newline`, whose text in the style fits the
first line's measure, with the justification range's shrink; a line too narrow for one word ends
after it. An automatic hyphen may end it only when the style keeps the face of every letter up to
the first `\newline` (colour, size, small capitals, OpenType features and tracking do; another
family, weight, width or italic does not); an authored `\-` ends it either way. With a drop cap, the
cap letters take their own style. A list's items take their list's first-line style; a marker keeps
its own. The first line's measure is the narrowest column of the thread less its indents, a split
paragraph's its lane, a spanning one's its span, a cell's the cell.

#### Baseline grid

`\document(baseline-grid: 12pt)` lays grid lines down every frame from its columns' top (after its
inset); either option may name a shared value (`\let(grid: 12pt)`). A paragraph with `baseline-grid-align: true`
moves each line down until its baseline is on the next grid line
([PUBLISHING](PUBLISHING.md#paragraph-flow)). A frame's columns share one grid, so lines stand level
across the gutter. An unaligned paragraph keeps its leading from where it starts, and the aligned
paragraph after it, as after a table, returns to the grid. Balanced columns balance on the grid; a
span band and the band below it measure from the frame's columns' top; a split paragraph's band
starts where its first baseline meets a grid line; a drop cap's first line and the line after it
are on the grid, the lines beside it at the cap's pitch; a table's cells and repeated rows keep
their leading, a continuing part's first row right below its repeated header rows; a marker stands
with its item's line. Text in no frame and overset text keep their leading.

| Problem | Code | When |
| --- | --- | --- |
| Tab stops | 3078 | stops not increasing positive lengths, more than the line needs, or a leader not text on one line |
| A tab stop without its place | 3416 | a record without `at`: that stop left out, the stops after it kept |
| Indent | 3080 | an indent out of range, at the value |
| First line before the edge | 3302 | a first indent more negative than the start indent (after a list's), at the paragraph, or at the option of `\document`, a `text-style` or a style that gives it |
| Drop cap | 3079 | a drop cap's lines or letters out of range, at the value |
| Unknown style | 3170 | a `drop-cap-style` or `first-line-style` naming no style, at the name |
| Split | 3081 | lanes or gutter out of range, at the value |
| Split columns | 3082 | lanes in a thread of unequal column widths, wider than the narrowest column, or outside frames: set without lanes |
| Split paragraph | 3083 | lanes with a drop cap, which stays, or in a turned table cell: set without lanes |
| Span | 3084 | a span neither `all` nor 2 or more, at the value |
| Span columns | 3085 | a span in a thread of frames differing in column count, width or gutter, or outside frames: set without it |
| Span paragraph | 3086 | a span on a split paragraph, one with a drop cap (kept), a list item (with its marker, also in a spanning table's cell), or a cell's paragraph spanning otherwise than its table: set without it |
| First-line style | 3087 | a style setting none of those properties, or any other (`language`, a text line, `overprint`, `text-stroke`), at the value |
| Baseline grid | 3088 | a grid no positive length, a start no length from zero, an alignment no Boolean, at the value |

### Generated structure

A declared command can build the same [structure](SCRIPTING.md#generated-native-vocabulary): a
heading with `id` and `numbering`, a list, a link, a reference, a figure with its caption. Ids share
the one namespace, so calls repeated with one id are a duplicate at the second; a library's generated
ids are qualified, `\ref(house.fig)`. Numbers count authored and generated entries together in output
order: an input a callback omitted counts nowhere, one it moved where it landed, one forwarded twice
once. Before trust only authored text is known, so a target only a call could make is not missing
until after trust. Generated structure grants no edit authority; its only source is its call
([EDITOR_APP](EDITOR_APP.md#structure-on-the-page)).

### Numbering, logical order and the outline

Every numbered thing (pages, headings, figures, tables, equations, footnotes, numbered lists)
takes these counter options. `numbering:` is a style, `arabic`, `roman`, `upper-roman`, `alpha`,
`upper-alpha`, `symbols` (*, †, ‡, §, ‖, ¶, then doubled) or `none` (the counter is off), which
gives the kind's default label, or a format string, the label itself: `{n}` is this counter (`{n:i}`, `{n:I}`, `{n:a}`,
`{n:A}`, `{n:*}` in another style), `{1}` to `{6}` the current heading numbers, each in its own
level's style, `{p}` a list item's parent label, `{tab}` a tab, and `{{` and `}}` a literal
brace, as in Python: `"Chapter {n}"`, `"Appendix {n:A}"`, `"Fig. {1}.{n}"`, `"{p}{n}."`,
`"Chapter {n}{tab}"`, `"{{{n}}}"`. A label's tab sets the text after it at the element's next
[tab stop](#tabs), its `tab-stops` or one every `tab-size`; in a list item's marker, which hangs
before its text, a tab is the gap from the label to the text (`marker-gap`), and a reference reads
a tab at either end of a label as nothing and one inside it as a space. It is written on the element, or in a style the element names
(`style:`, through `base`), or in a `for:` style of its kind (`\style(for: \heading(level: 1),
numbering: "Chapter {n}")`, `for: \figure`, `for: \list(kind: numbered)`; one of the exact level
wins over one of any level); `start: n`, a whole number from 1 to 4294967295 on any numbered
element and never in a style, restarts the counter there at `n` (`\heading(start: 1, style:
appendix){Tide tables}`). `label-style:` names a declared style whose text properties the
element's label takes over its own text's, and nothing else of it: a heading's number, a caption's
"Figure 3", an equation's number, a numbered list's item labels, a note's number before its text.
It comes from the element (a caption's from its figure or table, an item's from its list), its
`style:` chain, else its kind's `for:` styles; an element a command builds takes it from the last
two. A note's mark in the text is styled by `mark-style:` ("Notes"). Headings are unnumbered unless a numbering says otherwise; a numbered heading's default
label is the numbers of its level and those above it joined by dots (`1.2`), and its counter
restarts at any heading of a smaller level number. Figures are numbered by default, `Figure {n}`, and
restart at level-k headings when their `for:` style's format reads `{k}`. Numbered list items
default to `{n}.`, `({n:a})` and `{n:i}.` by nesting depth. The label prefixes a heading, a caption takes it with its `label-separator`, a full stop and a space unless set (`Figure
3.`), and `\ref` and the outline show it alone. `label-separator` is a String of at most 15 bytes
with no control character, written on the `\caption`, in its `style:` chain or in a
`for: \caption` style, so a document writes it once (`\style(for: \caption, label-separator:
": ")` gives "Abbildung 1: …"); a value out of range or of another kind is problem 3603 at it, the
default standing in. Misuse is located: a heading, figure or list's own value
in typography, a style's as problem 3057; a placeholder the element does not take (`{p}` outside a
list), an unclosed `{` or a lone `}` is problem 3600 (a list's 3601) at those bytes, its default
label standing in. In the Outline, a selected heading or figure offers
**Numbering of level N headings** or **of figures**, which writes `numbering:` into that `for:`
style, or declares one, in one Undo step. With the caret in any numbered element (a heading, a
figure's caption, a table's cell, a note, an equation), Properties' **Numbering** section has the
same fields for every kind: Numbering, Restart at, Label style and a note's Mark style, written into
the kind's `for:` style (or a new one), and This one's numbering and Start here at, written on the element;
an empty field removes its option. `reset-at:` in a counter's style says where it restarts
by itself: `\heading(level: k)` at every heading of level k or a lower one, `none` never
(`\style(for: \heading(level: 2), reset-at: none)` numbers sections on across chapters); without
one a heading restarts at any heading of a smaller level number, and a figure, table, equation or note
at the headings its format reads. `reset-at: page` and any other value are problem 3171. Each
figure kind counts apart (`\figure(kind: plate)`, the kind a name, `figure` the default): its
default label is `Figure {n}`, `Listing {n}`, or the kind's name capitalised (`Plate {n}`), and
`for: \figure(kind: plate)` (specificity 1) beats `for: \figure`, which every kind takes. A list
of figures is `\contents(\figure)` or `\contents(\figure(kind: plate))`, each numbered figure
of that kind with its caption and, with `page-numbers: true`, its page; Outline → **List of
figures** writes one on an empty line, and Properties' **List** › **Numbering** writes `numbering:`
on the `\list` round the caret, one Undo step. A list a command builds is numbered and marked as a
written one. Not implemented: `reset-at: page` (a note's number would depend on the page it is set
on). <!-- refused 3171: \style(for: \footnote, numbering: arabic, reset-at: page)\n\paginate(a){x\footnote{n}} --> A label is as long as its format and numbers make it. Counters
follow logical order, never paint order or coordinates: page order, a paginate's text at its
first page and a story at its first frame (frames on one page in source order), with the
stories named by `\document(reading-order: [cover, article, colophon])` moved to the front. An
unplaced story stays outside reading order even when listed. The text of each artwork frame,
header or footer has its own counters, shared by every copy. Its headings never enter the
outline or supply running heads. A single name is written `[cover]`. A missing or repeated name is refused. The index is built from
source with the publishing graph, in time proportional to authored nodes, and never reads
layout.

The Outline panel reads the same index, without layout, and adds what calls generated once the
current revision has been composed under trust: it reveals a heading's or
figure's real source and never inverts generated text. **Rename id** is one checked
transaction over the declaration and every `\ref` and `\link` in the authored tree,
furniture included: exactly those Symbol bytes change, as one Undo step. It refuses a missing
or duplicated declaration, an invalid name, and a name already declared or referenced (a
dangling reference would silently bind). A reference spelled inside Lua text is not authored
vocabulary and does not change.


### \heading

| Command | Options | Meaning |
| --- | --- | --- |
| `\heading` | subject `id`, `level, numbering, start, contents, label-style, style, indent-next`, paragraph properties | A heading; level defaults to 1. |

<!-- options: heading -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `level` | How deep the heading is: 1 for a chapter, 2 for a section, down to 6. | a whole number from 1 to 6 | `1` | — | no |
| `numbering` | How it is numbered: a style such as `arabic` or `roman`, a format, or `none`. | a counter style's name, none, or a format such as "Chapter {n}"; also on `\style` | `none` | — | its style, then for: \heading |
| `start` | The number to go on counting from. | a whole number, 1 or more | its counter goes on | — | no |
| `indent-next` | Whether the first line of the paragraph after it keeps its indent. | a Boolean: false where the paragraph directly after it takes no first indent it inherits (LANGUAGE §4); never inherited; also on `\style` | `false` | — | its style, then for: \heading |
| `label-style` | The style of its number or label. | a declared style's name; also on `\style` | its element's own style | — | its style, then for: \heading |
| `id` | A name for it, by which the rest of the document refers to it. | a Symbol, the subject; also on `\item`, `\equation`, `\figure`, `\table`, `\footnote`, `\endnote`, `\frame`, `\paginate`, `\page`, `\story`, `\rectangle`, `\ellipse`, `\path`, `\group`, `\union`, `\intersect`, `\subtract` | no id | — | no |
| `style` | A style to start from; the options written here go before it. | a declared style's name; also on `\quote`, `\title`, `\author`, `\list`, `\item`, `\link`, `\verb`, `\verbatim`, `\equation`, `\figure`, `\caption`, `\table`, `\row`, `\cell`, `\contents`, `\footnote`, `\endnote`, `\format`, `\block` | its `for:` styles | — | no |
| `contents` | Whether `\contents` lists it. | a Boolean: whether `\contents` lists it; also on `\figure`, `\table` | `true` | — | no |
<!-- options:end -->

A heading titles the text after it; its level ranks it.

```litryn
\heading(intro){Recoverable writing}
A paragraph may follow on the next line.
\heading(method, level: 2){Method}
```

#### Exact behaviour

`numbering:` and `start:` are [counter options](#numbering-logical-order-and-the-outline). It ends
the paragraph before it and starts a new one ([Blocks inside a
paragraph](#blocks-inside-a-paragraph)); its body is [inline text](#inline-and-paragraph-scope).
Level, id and numbering say what it is; its look comes from `for: \heading` styles, one level's
before all levels' ([matching](#style)), over its [built-in look](#built-in-looks), and restyling
never changes its level, id or place in the outline. Lua's `doc.heading`
([SCRIPTING](SCRIPTING.md#native-heading-content)) makes one with the same defaults.

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| Heading in inline text | 3321 | inside a formatting command or another heading |
| Heading out of form | 3018, 3035 | an unknown, duplicate or mistyped option or a level outside 1 to 6: the problem of its kind, at the heading, which stands as its bytes |
| A second paragraph | 3301 | a blank line that a shared value or a command brings into its body: at that call, which stands as its bytes in the heading |

### \emph, \strong, \strike, \underline, \color, \format

| Command | Options | Meaning |
| --- | --- | --- |
| `\emph`, `\strong` | — | Emphasis and importance (semantic). |
| `\strike`, `\underline` | — | Short forms of one text property each. |
| `\color` | subject `color`, or the colour's parts (`r, g, b`, …) | The short form of `\format(color: …)`: `\color(rust){…}`, `\color(#c80000){…}`, `\color(r: 200, g: 0, b: 0){…}`. |
| `\format` | subject `style`, character properties | Applies a style and character properties to text within a paragraph; always inline. |

<!-- options: color, a colour -->
| Context | Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- | --- |
| color | `r` | How much red, from 0 to 255. | a whole number from 0 to 255, with `g` and `b`; also on `\tint`, an a colour | required | — | no |
| color | `g` | How much green, from 0 to 255. | a whole number from 0 to 255, with `r` and `b`; also on `\tint`, an a colour | required | — | no |
| color | `b` | How much blue, from 0 to 255; with `l` and `a`, from blue (negative) to yellow (positive). | a whole number from 0 to 255, with `r` and `g`; or a number from -128 to 127, with `l` and `a`; also on `\tint`, an a colour | required | — | no |
| color | `c` | How much cyan ink. | a share from 0% to 100% in whole hundredths of a percent, a finer one refused, with `m`, `y` and `k`; also on `\tint`, an a colour | required | — | no |
| color | `m` | How much magenta ink. | a share from 0% to 100% in whole hundredths of a percent, a finer one refused, with `c`, `y` and `k`; also on `\tint`, an a colour | required | — | no |
| color | `y` | How much yellow ink. | a share from 0% to 100% in whole hundredths of a percent, a finer one refused, with `c`, `m` and `k`; also on `\tint`, an a colour | required | — | no |
| color | `k` | How much black ink. | a share from 0% to 100% in whole hundredths of a percent, a finer one refused, with `c`, `m` and `y`; also on `\tint`, an a colour | required | — | no |
| color | `gray` | How dark a grey, from 0% (white) to 100% (black). | a share from 0% to 100% in whole hundredths of a percent, a finer one refused: how dark a grey, alone; also on `\tint`, an a colour | required | — | no |
| color | `l` | How light the colour is, from 0 (black) to 100 (white). | a number from 0 to 100 in whole hundredths, a finer one refused, with `a` and `b`; also on `\tint`, an a colour | required | — | no |
| color | `a` | From green (negative) to red (positive). | a number from -128 to 127 in whole hundredths, a finer one refused, with `l` and `b`; also on `\tint`, an a colour | required | — | no |
| a colour | `spot` | The name of a special ink, printed from a plate of its own. | a String: the name of an ink of its own, with `fallback` | required | — | no |
| a colour | `fallback` | The CMYK colour that stands for the special ink where it is not used. | a colour of `c`, `m`, `y` and `k`: what stands for the `spot` ink where it is not used | required | — | no |
<!-- options:end -->

`\emph` and `\strong` mark emphasis and importance; the others set text properties within a
paragraph.

```litryn
The \emph{Heron} sails at \strong{six}, \color(rust){weather permitting}.
\format(caption, italic: false){Figures are approximate.}
```

#### Exact behaviour

Each takes one body of [inline text](#inline-and-paragraph-scope). Each short form is one `\format`
(P1); `\color` takes its colour as the subject or its parts as options, as `\tint` does, and none of
`r g b c m y k l a gray spot fallback` is another option of either. `\emph`, `\strong`, `\strike`
and `\underline` take no options, `\color` no others. `\format(name, …)` applies its own text
properties, then its style's, and only ever text properties. `\emph`'s built-in look is `italic:
toggle`, so emphasis in italic text, a nested `\emph` too, is upright, while `\strong` in `\strong`
stays bold; libraries and Lua's `doc.format` take `toggle` too.

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| Paragraph property on `\format` | 3018 | a paragraph or composition property, at the option |
| Unknown style | 3170 | a style no `\style` declares, at the name |
| Not a `for:` target | 3042 | `for: \strike`, `\underline`, `\color` or `\format` |
| Block in inline text | 3321 | [Where blocks stand](#where-blocks-stand) |

### \block, \align

| Command | Options | Meaning |
| --- | --- | --- |
| `\block` | subject `style`, `indent-next`, paragraph properties | Applies a style and paragraph properties to whole paragraphs, and is the paragraph box of callouts and sidebars. |
| `\align` | subject `align` | The short form of `\block(align: …)`: `\align(center){…}`. |

<!-- options: block, align -->
| Context | Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- | --- |
| block | `indent-next` | Whether the first line of the paragraph after it keeps its indent. | a Boolean: false where the paragraph directly after it takes no first indent it inherits (LANGUAGE §4); never inherited | `true` | — | its style |
| align | `align` | Which side the lines keep to, or `justify` to fill the whole width. | the Symbol a style's `align` takes, the subject | required | — | no |
<!-- options:end -->

`\block` styles whole paragraphs; with a box it is a callout or a sidebar.

```litryn
\block(callout, start-indent: 6mm){Check the tables before you sail.

Slack water lasts minutes.}

\align(center){The harbour office opens at six.}
```

#### Exact behaviour

Its subject is a style; its own paragraph and composition properties and box are flat options,
before its style's, and pass to everything inside by [the inheritance rule](#style). Its body holds
[block content](#where-blocks-stand), and it ends the paragraph before it and starts a new one.
Adding or removing an option never changes structure.

`\align` is that `\block` with its alignment alone (P1): it takes every value of `align`, no other
option, and what is said here of a `\block` holds for it.

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| Block in inline text | 3321 | inside a formatting command (`\emph{\block{…}}`) |
| Unknown style | 3170 | a style no `\style` declares, at the name |

### \quote

| Command | Options | Meaning |
| --- | --- | --- |
| `\quote` | paragraph properties, `style, indent-next` | A block quotation. |

<!-- options: quote -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `indent-next` | Whether the first line of the paragraph after it keeps its indent. | a Boolean: false where the paragraph directly after it takes no first indent it inherits (LANGUAGE §4); never inherited | `true` | — | its style, then for: \quote |
<!-- options:end -->

`\quote` is a block quotation.

```litryn
The harbour master's notice reads
\quote{Slack water lasts minutes.}
and is posted each morning.
```

#### Exact behaviour

A quote is a paragraph scope, as a `\block` is; its [built-in look](#built-in-looks) sets it a step
in from the text it stands in, at both sides ([Indents](#indents)). It may stand among a paragraph's
lines and holds [block content](#where-blocks-stand); in PDF it is a `BlockQuote`
([OUTPUT](OUTPUT.md#tagged-pdf-profile)).

### \title, \author

| Command | Options | Meaning |
| --- | --- | --- |
| `\title`, `\author` | paragraph properties, `style, indent-next` | The document's title and an author, written where they are set; the PDF's title and author. |

<!-- options: title -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `indent-next` | Whether the first line of the paragraph after it keeps its indent. | a Boolean: false where the paragraph directly after it takes no first indent it inherits (LANGUAGE §4); never inherited | `false` | — | its style, then for: \title |
<!-- options:end -->

<!-- options: author -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `indent-next` | Whether the first line of the paragraph after it keeps its indent. | a Boolean: false where the paragraph directly after it takes no first indent it inherits (LANGUAGE §4); never inherited | `false` | — | its style, then for: \author |
<!-- options:end -->

`\title` and `\author` set a title block in the text, and give the PDF its title and author.

```litryn
\paginate(report){
\title{The Lower Reach}

\author{A. Writer}

The survey began in March.
}
```

#### Exact behaviour

Each is a paragraph scope, as a `\block` is, and stands where [block content](#where-blocks-stand)
does: a paginate's text, a story's, a frame's on a cover. Their [built-in look](#built-in-looks)
centres them, the title at twice the size of the text around it. Neither is a heading: neither is
numbered, listed by `\contents`, in the outline or among the bookmarks, so a document's sections
stay at level 1.

The PDF's title is the plain text of the first `\title` in reading order, its author the plain text
of every `\author`, joined with ", "; a `title:` or `author:` written on `\document` is used instead.
`\ref(\title)` shows that title, a header's running title included, and nothing where the text has
none; it takes no `show:` but `title`, and no `which:` or `from:`.

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| Block in inline text | 3321 | inside a formatting command (`\emph{\title{…}}`) |
| Unknown style | 3170 | a style no `\style` declares, at the name |

### \list, \item

| Command | Options | Meaning |
| --- | --- | --- |
| `\list` + `\item` | `\list`: `kind, start, numbering, label-style, style, indent-next`, paragraph properties; `\item`: subject `id`, `style`, paragraph properties | Lists, `kind: bulleted` (default) or `numbered`; `kind` and `level` (the nesting depth) are identifying for `for:`. |

<!-- options: list -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `kind` | Whether the items have bullets or numbers. | bulleted or numbered, identifying; bulleted when omitted | `bulleted` | — | no |
| `indent-next` | Whether the first line of the paragraph after it keeps its indent. | a Boolean: false where the paragraph directly after it takes no first indent it inherits (LANGUAGE §4); never inherited | `true` | — | its style, then for: \list |
| `numbering` | How it is numbered: a style such as `arabic` or `roman`, a format, or `none`. | a counter style's name, none, or a format such as "{p}{n}." | "{n}.", "({n:a})" and "{n:i}." at nesting depths 1 to 3, then again | — | its style, then for: \list(kind: numbered) |
| `start` | The number to go on counting from. | a whole number, 1 or more | `1` | — | no |
| `label-style` | The style of its number or label. | a declared style's name | its element's own style | — | its style, then for: \list(kind: numbered) |
<!-- options:end -->

A list of items, bulleted or numbered; a list in an item nests.

```litryn
\list(kind: numbered, start: 3){
\item{Unpack the release.}
\item{Run it.
\list{\item{A nested point.}}}
}
```

#### Exact behaviour

##### Lists

`\list` holds only `\item`s and the spaces, tabs and line breaks between them. It stands wherever
[block content](#where-blocks-stand) does, also inside a paragraph. **A list's kind says whether it
is numbered; `numbering:` says how its numbers look.** `kind:` is identifying, always written by
name, and so is `level`, the depth, set by nesting: each kind has its own looks by depth (`for:
\list(kind: numbered, level: 2)`). `numbering: none` on a numbered list shows no labels. A bulleted
list has no counter: its items' look is `marker:`. A style property its kind does not use is
ignored.

An item's body is [block content](#where-blocks-stand). Markers are generated, read-only, one line,
and take no block extent. A marker ends `marker-gap` before its item's text, in the item's
[indent](#indents) or, where that is smaller, outside the column: `\list(start-indent: 0pt)`. An
item may open with a nested list, `\item{\list{\item{…}}}`: both markers, each at its own item's
indent, stand on the nested item's first line, after its `space-before` alone. Where the inner one
would stand over the outer one, that one ends its `marker-gap` before it, further left. Per
property an item takes its own options and `style:` (`\item(italic: true){…}`), its `for: \item`
styles, its list's options and style, then the list's `for:` styles and
[built-in look](#built-in-looks); a list's own style numbers its items before a `for: \list` style.
`marker:` and `marker-gap:` are paragraph properties of the items, set on the list, its style or its
`for:` styles: `\style(for: \list(kind: bulleted), marker: "–")`.

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| List counter | 3349 | `numbering:` or `start:` on a bulleted list, at the option |
| List marker | 3350 | `marker:` on a numbered list, at the option |
| Marker | 3172 | a `marker:` no string of 1 to 15 bytes, a `marker-gap:` no length of zero or more |
| List depth | 2002 | lists nested more than eight deep |
| Part out of place | 3321 | `\item` outside `\list` |

### \link, \ref

| Command | Options | Meaning |
| --- | --- | --- |
| `\link`, `\ref` | subject `target`; `\link` also `style`, character properties; `\ref` also `show, which, from` | Links and generated cross-references; any element with an id is a target, and a heading kind, `\ref(\heading(level: 1))`, is the current one on the page (running heads). |

<!-- options: link, ref -->
| Context | Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- | --- |
| ref | `show` | What to write of the target: its label, number, title or page. | label, number, title, label-title or page: what a reference shows of its target; label when omitted | `label` | — | no |
| link | `target` | Where the link leads: the id of a place in the document, or an address. | an element's id, or a String, an address that names its scheme; the subject | required: where it leads | — | no |
| ref | `target` | The id of the place to refer to, or a kind of heading for a running head. | an element's id, `\title`, or a kind of heading, `\heading(level: 1)`, for a running head; the subject | required: what it names | — | no |
| ref | `which` | Which of a page's headings a running head shows: its first or its last. | first or last: which of a page's headings of that kind a running head shows; only with a kind of heading | the last before the page's first | — | no |
| ref | `from` | The text whose headings a running head shows, by its id. | a paginate's or story's id: whose headings a running head shows; only with a kind of heading | the page's own text | — | no |
<!-- options:end -->

`\link` makes its text lead to an address or an element; `\ref` writes an element's label, number,
title or page.

```litryn
\heading(method){Method}
See \ref(method) on page \ref(method, show: page), or \link("https://example.org"){the archive}.
```

#### Exact behaviour

**References**: any element with an id is a target, in the one namespace of ids ([Names](#names)).
An id is an authored identity, not an offset, page or occurrence, so it survives unrelated edits.
Generated Content follows [the same rules](#generated-structure).

`\link` takes one target, an address naming its scheme or an id, round inline text that stays
editable; a `for: \link` style gives its look,
never what it does. In PDF a link and a `\ref` are [annotations](OUTPUT.md#pdf-links).

`\ref(intro)` is read-only text resolved before layout, never read as markup: the target's label
("1.2", "Figure 3", "Chapter II"). `show: number` is the label from its format's first placeholder
to its last ("II" of "Chapter II", "2-1" of "Fig. 2-1"); `show: label-title` the label, a space and
the title ("1.3 The ford"). A label, number or title the target lacks, and a missing target, stand
as `?` ("? The ford"), never as something else or nothing. These, and a duplicate id, never stop
editing; preflight, export and `litryn compile` (exit 7) refuse them. What the editor offers is
[EDITOR_APP's](EDITOR_APP.md#structure-on-the-page).

**Page references.** `\ref(intro, show: page)`, in any text, is the label of the page its target's
first line was set on, in that page's numbering ("4", "iv", "A-4"). The document is composed again
while a page reference read another page than its target's, at most four times (§12); the first
composition reads `1` for every page reference, never an earlier result. An overset target shows
`?`. A page, frame, story or paginate has no label,
number or title of its own, so `\ref(map)` to one is `\ref(map, show: page)`: a page's own label, a
frame's page's ("continued on page 34"), the page of a story's or paginate's first line. A `\link`
to one leads to the page, the frame's top left, or the first line ([PDF links](OUTPUT.md#pdf-links)).
An artwork's ids are its own and no targets.

**Running heads.** With a heading kind as its subject, `\ref(\heading(level: 1), show: title)` (or
`\heading` for any level) is the heading of that kind current on the page of the repeated text
holding it: an artwork's frame text, painted by a decoration or a use. `which: first` or `last` is
the first or last on the page; without it, or with none on the page, the last on an earlier page,
the last in reading order of several. `from: notes` names the paginate or story whose headings are
read; by default a paginate's page reads that paginate's (a page in its text too), and any other
designed page every text owner's. Where none qualifies, as before the first heading, it shows
nothing. It is resolved from where each heading's first line was set.

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| Duplicate id | 3271 | another element already has this id, at the second's id, which is left out: references reach the first |
| Missing target | 2001 | no element has this id; stands as `?` |
| Target not output | 2003 | the target is on a [non-printing layer](PUBLISHING.md#layers), at the reference |
| Unnumbered target | 2006 | a label or number asked of a target with none; stands as `?` |
| Untitled target | 2007 | a title asked of a target with none; stands as `?` |
| Page references unsettled | 3077 | not settled after four compositions, at the first in source order; blocks output |
| No such part | 3035 | `show: number`, `title` or `label-title` on a page, frame, story or paginate, at the option |
| Not a running head | 3035 | `which:` or `from:` on a reference to an id, at the option |
| **Not implemented**: running head in its own text | 3035 | <!-- refused 3035: \paginate(a){\heading{H}\n\n\ref(\heading, show: title)} --> in a text owner's own text, whose pages would depend on it: at the heading kind |

### \verb, \verbatim

| Command | Options | Meaning |
| --- | --- | --- |
| `\verb`, `\verbatim` | `style`, text properties; `\verbatim`: `indent-next` | Text shown exactly as written, inline and as a block. The body is literal: nothing inside is markup, braces only nest. |

<!-- options: verbatim -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `indent-next` | Whether the first line of the paragraph after it keeps its indent. | a Boolean: false where the paragraph directly after it takes no first indent it inherits (LANGUAGE §4); never inherited | `true` | — | its style, then for: \verbatim |
<!-- options:end -->

`\verb` shows text exactly as written within a line; `\verbatim` shows lines of it as a block.

```litryn
Run \verb[[tool --help]] for options.

\verbatim[[
local function greet(name)
    return "Hello, " .. name
end
]]
```

#### Exact behaviour

##### Literal text

A literal group `[[…]]` (or `[=[…]=]`, `[==[…]==]`, … when the text holds `]]`) gives exact text as
a command's body or as an option value: nothing inside it is markup.

```litryn
\format(font-size: 14pt)[[Write \strong{bold} and -- comments literally.]]
\heading(level: 2)[=[Why ]] needs a level]=]
```

Outside `\verb` and `\verbatim` its spaces and line endings show as prose whitespace, and a blank
line in it never splits the paragraph. A Lua command receives a literal body as Content and a
literal value as a String. [FRONTEND](FRONTEND.md#literal-groups) owns the exact delimiter and
line-ending rules.

##### Code and listings

Each takes exactly one literal body: braces read literally, in which braces only nest and commands,
comments and backslashes are text, or a literal group for text whose braces do not balance. Code is
set in the release's JetBrains Mono, the surrounding families behind it for what that lacks, at 0.85
of the surrounding size; a style gives another:
`\style(for: \verb, font-family: "IBM Plex Mono", font-size: 1em)`. Lua writes them with `doc.verb` and
`doc.verbatim`.

In `\verb` every space and tab shows as one space and a line ending as a space. A `\verbatim` is
block content and may stand inside a paragraph. Its spaces, line endings and blank lines show
exactly, each line ending a forced break within one paragraph, and each tab is aligned by the
paragraph's [tab stops](#tabs). It may be indented in the source: the indentation its lines share
(the longest run of spaces and tabs, byte for byte, beginning every line that holds anything else;
a line of only spaces and tabs loses as much of it as it holds) is not shown; those bytes stay in the
source. Its closing brace or bracket may stand on a line of its own, indented or not: where only
spaces and tabs come before it, that line and the line ending before it are no part of the text. A
blank line above that one is, whether it is empty or holds spaces.

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| Literal group not closed | 17 | `[[` with no `]]`, at its end |
| No literal body | 3301 | at the command |
| Listing in inline text | 3321 | `\verbatim` inside a formatting command or another inline body |

### \equation

| Command | Options | Meaning |
| --- | --- | --- |
| `\equation` | subject `id`, `numbering, start, label-style, anchor, align, span, style, indent-next` | Displayed mathematics, placed as a table is; inline maths is `\( … \)`. |

<!-- options: equation -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `indent-next` | Whether the first line of the paragraph after it keeps its indent. | a Boolean: false where the paragraph directly after it takes no first indent it inherits (LANGUAGE §4); never inherited | `true` | — | its style, then for: \equation |
| `numbering` | How it is numbered: a style such as `arabic` or `roman`, a format, or `none`. | a counter style's name, none, or a format such as "({n})" | `none` | — | its style, then for: \equation |
| `start` | The number to go on counting from. | a whole number, 1 or more | its counter goes on | — | no |
| `label-style` | The style of its number or label. | a declared style's name | its element's own style | — | its style, then for: \equation |
| `anchor` | Where the equation stands: on lines of its own. | `above`, on its own lines where it is written; no other is implemented | `above` | — | no |
| `align` | Where the equation stands when it is narrower than its column. | `start`, `center`, `end`, `left`, `right`, `outside` or `inside`: where the equation stands across its column | `center` | — | its style, then for: \equation, then the nearest element round it that says a place |
| `span` | How many of its frame's columns the equation runs across. | `none`, `all` of its frame's columns or 2 or more of them from the first | `none` | — | no |
<!-- options:end -->

`\equation` sets mathematics on lines of its own; `\( … \)` sets it within a line. Both read LaTeX's
maths notation.

```litryn
The mean is \(\bar{x} = \frac{1}{n}\sum_{i=1}^{n} x_i\).
\equation(motion, numbering: arabic){v &= u + at \\ s &= ut + \frac{1}{2}at^2}
```

#### Exact behaviour

`numbering:` and `start:` are [counter options](#numbering-logical-order-and-the-outline). `anchor`
(`above` only), `align` and `span` place it as [figures and tables](#8-writing-details) are. Its
body is read literally, as `\verb`'s is.

##### Maths

Inside `\( … \)` and `\equation` is Litryn's maths notation, a closed set of names and characters
read without executing anything; Litryn commands do not apply inside. Its spellings follow LaTeX's.
In maths `\\` ends a row and `~` is a word space; text's escapes are [§2's](#comments-and-escapes).
[TEXT_COMPOSITION](TEXT_COMPOSITION.md#maths) gives every layout rule and value.

**Letters and characters.** A Latin letter is an italic maths letter (`h` is U+210E), a digit
upright. `\mathrm{…}` sets its Latin letters and lowercase Greek upright, `\mathbf{…}` its Latin
letters, digits and capital Greek bold. Greek is `\alpha` … `\omega` (italic), `\varepsilon`,
`\vartheta`, `\varphi`, `\varrho`, `\varsigma`, `\varpi`, and `\Gamma` … `\Omega` (upright). `\{`,
`\}`, `\#`, `\$`, `\%`, `\&` and `\_` write those characters, `\|` a double bar (‖). Any other
character outside ASCII is an ordinary symbol from the maths face.

**Classes and spacing.** Every item of maths has a class, which decides the space beside it and
where a line may break:

| Class | Items |
| --- | --- |
| Ordinary | letters, digits, Greek, `/`, `.`, `@`, the bar and double bar, `\infty \partial \nabla \forall \exists \emptyset \varnothing \hbar \ell \prime \angle \neg \lnot \top \bot \Re \Im \aleph \triangle \vdots \backslash \vert \Vert`, any other character, a `{…}` group, `\text{…}`, `\frac`, `\sqrt`, an accent |
| Large operator | `\sum \prod \coprod \bigcup \bigcap \int \iint \iiint \oint`; the upright names `\lim \max \min \sup \inf \det \gcd \Pr \sin \cos \tan \cot \sec \csc \arcsin \arccos \arctan \sinh \cosh \tanh \log \ln \lg \exp \deg \arg \dim \ker \hom`; `\operatorname{…}` |
| Binary operator | `+`, `-` (a minus sign), `*` (∗), `\pm \mp \times \div \cdot \ast \star \circ \bullet \cap \cup \wedge \land \vee \lor \setminus \oplus \ominus \otimes \odot` |
| Relation | `=`, `<`, `>`, `:`, `\le \leq \ge \geq \ne \neq \equiv \approx \sim \simeq \cong \propto \subset \supset \subseteq \supseteq \in \notin \ni \to \rightarrow \gets \leftarrow \leftrightarrow \Rightarrow \Leftarrow \Leftrightarrow \implies \iff \mapsto \longrightarrow \uparrow \downarrow \ll \gg \perp \parallel \mid \prec \succ \models \vdash` |
| Opening | `(`, `[`, `\{`, `\langle \lfloor \lceil \lvert \lVert` |
| Closing | `)`, `]`, `!`, `?`, `\}`, `\rangle \rfloor \rceil \rvert \rVert` |
| Punctuation | `,`, `;`, `\colon` |
| Inner | `\ldots \dots \cdots \ddots`, `\binom`, `\left … \right`, a matrix |

A script takes its base's class, and a binary operator with nothing to stand between is ordinary, so
`-x` and `= -1` are minus signs. The classes set the space between items, as TeX does.

**Scripts.** `^` and `_` take one item or a `{…}` group (`x^2`, `a_{i+1}`), at most one of each.
Primes `f'` (up to four) are a superscript written before what `^` adds: `f'^2` sets ′2. `\sum`,
`\prod`, `\coprod`, `\bigcup`, `\bigcap`, `\lim`, `\max`, `\min`, `\sup`, `\inf`, `\det`, `\gcd` and
`\Pr` take their limits above and below in an equation and beside in a line; integrals and the other
names take them beside; `\limits` or `\nolimits` after an operator says otherwise.

**Forms.** `\frac{a}{b}` sets `a` over `b` with a rule, and `\binom{n}{k}` without a rule in grown
parentheses. `\sqrt{x}` and `\sqrt[n]{x}` grow a radical sign over `x`, its degree in the crook.
`\hat`, `\bar`, `\vec`, `\dot` and `\tilde` set an accent over their argument. `\left` and `\right`
grow a delimiter to cover what they enclose: `( ) [ ] \{ \} | \| / < >` (`<` and `>` are angle
brackets there), `\langle \rangle \lfloor \rfloor \lceil \rceil \lvert \rvert \lVert \rVert \vert
\Vert \backslash`, or `.` for none. `\begin{pmatrix} … \end{pmatrix}` and `bmatrix` hold rows of
cells, `&` between cells. `\text{…}` and `\operatorname{…}` set upright text in the maths face, its
spaces kept, the second as a named operator. Spaces: `\,` thin, `\:` and `\>` medium, `\;` thick,
`\!` a negative thin space, `\quad` one em, `\qquad` two, `\ ` a word space.

**Faces.** Maths is set from the OpenType MATH table of its face: by default the release's STIX Two
Math, which a host adds when the document holds maths or Lua (`litryn compile` reads the build's
own, or `--math-font FILE`). `math-font` inherits as `font-family` does: `\font("Fira Math", file:
"FiraMath-Regular.otf")` with `\style(body, math-font: "Fira Math")`. Its face is the family's
regular one. `"STIX Two Math"` and the [catalogue's](#font-catalogue) maths families need no
`\font`; a family declared under such a name is its declaration's. Lua sets it with
`doc.format{math_font = …}`, and `doc.math(s)` and `doc.equation{s, …}` generate the same maths as
the source forms.

**In a line.** Inline maths is one object of its line, which grows to hold it. It breaks only after
a binary operator or relation of its outermost list, when some item follows that is no relation;
never in an `\equation` or inside `\nobreak{…}`; the operator is not repeated. In a justified line
its outermost medium and thick spaces stretch with the word spaces, at most 255 in a piece (§12
"Limits"). Glyph scaling and letter spacing never reach maths.

**Equations.** An `\equation` is a paragraph of its own, set at display size. `&` aligns its rows:
the parts between `&`s stand in columns, alternately ending at their right and starting at their
left, so `a &= b` aligns on the `=`.

**Where maths stands.** Inline maths stands in any text, in a [prose script](#scripts-in-prose) at
the script's size and baseline. A title carries its maths as notation, so a contents entry, a
running head and `\ref(id, show: title)` set it again in their own size and `math-font`, and its
plain text (for bookmarks and search) is the notation. An equation in a note, a list item or a quote
is a block there; a footnote's equations are numbered after its text's. In a PDF each maths is a
`Formula` whose alternative text is its notation as written
([OUTPUT](OUTPUT.md#pdf-fonts)).

#### Refusals

Maths that does not read is located where reading stops, inside its notation, and stands in as its
bytes while the rest composes ([Problems and their stand-ins](#problems-and-their-stand-ins)).

| Problem | Code | When |
| --- | --- | --- |
| Maths not closed | 18 | `\(` with no `\)` |
| Unknown maths name | 3150 | a name maths does not have, an environment other than `pmatrix` and `bmatrix`, or a Litryn command; the quick fix and `litryn compile` name a close one, `\sqrt` for `\sqr` |
| Malformed maths | 3151 | a missing argument, an unbalanced brace, a lone `\left`, `\right` or `\end`, or a second superscript or subscript |
| Bytes that are not text | 3380 | the first of them in the notation, `\text{…}` included |
| Rows in inline maths | 3152 | `&` or `\\` in inline maths, or in an equation away from its top level |
| Maths nested too deeply | 3202 | groups, scripts and arguments nested deeper than 48, at the one that opens past it |
| Maths that cannot be set | 3153 | a character its face has no glyph for, which shows as that face's box; no maths face at all, where the maths stands as a mark |
| Maths too large to place | 3203 | a part that cannot break across lines past its size [limit](#limits), at the maths: drawn as far as the limit |
| Not a maths face | 3154 | a `math-font` neither declared nor the release's, or whose face has no MATH table, at the maths it would set, once for each name: set in the release's (at the `\contents` or `\ref` setting a title) |
| Equation in inline text | 3321, 3307 | in a heading, a caption or a prose script (3321); one in the text a command forwards into one of these is 3307 |
| Equation set at its end | 3345 | `align: end` on a numbered equation |

### \figure, \caption

| Command | Options | Meaning |
| --- | --- | --- |
| `\figure` + `\caption` | subject `id`, `kind, numbering, start, label-style, contents, anchor, span, align, x, y, style, indent-next`; a caption `label-separator, style`, paragraph properties | A numbered place in the text for a picture, a caption or both; each `kind` has its own counter. |

<!-- options: figure, figure picture, caption -->
| Context | Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- | --- |
| figure | `anchor` | Where the figure stands: where written, at the column's top or foot, or in the margin. | `above`, on its own lines where it is written, `top` or `bottom` of the column where its anchor line falls, with its caption, or `outside` or `inside`, a margin note beside its anchor line (LANGUAGE "Inside and outside") with no caption; `inline` is not implemented | `above` | — | no |
| figure | `span` | How many of its frame's columns the figure runs across. | `none`, `all` of its frame's columns or 2 or more of them from the first, its caption with it; not on a margin note | `none` | — | no |
| figure | `align` | Where the figure stands when it is narrower than its column. | `start`, `center`, `end`, `left`, `right`, `outside` or `inside` sets where a figure narrower than its column stands. The last two follow the page side (LANGUAGE "Inside and outside") | `center` | — | its style, then for: \figure, then the nearest element round it that says a place |
| figure picture | `width` | The width of the picture's box. | a positive absolute Length | required with `height`; neither is its picture's natural size | — | no |
| figure picture | `height` | The height of the picture's box. | a positive absolute Length | required with `width`; neither is its picture's natural size | — | no |
| figure picture | `fit` | How the picture is scaled into its box. | `contain`, `cover` or `stretch`: the image fitted into the box, as a group fits its children | unfitted: the image's natural size from the box's top left | — | no |
| figure picture | `clip` | Hides what reaches outside the picture's box. | `bounds`, the box | unclipped | — | no |
| figure | `kind` | What it is counted and listed as, such as `plate`. | any word, identifying: the kind it is counted and listed by, `"Plate {n}"` for plate; figure when omitted | `figure` | — | no |
| figure | `indent-next` | Whether the first line of the paragraph after it keeps its indent. | a Boolean: false where the paragraph directly after it takes no first indent it inherits (LANGUAGE §4); never inherited | `true` | — | its style, then for: \figure |
| figure | `numbering` | How it is numbered: a style such as `arabic` or `roman`, a format, or `none`. | a counter style's name, none, or a format such as "Plate {n}" | `arabic` | — | its style, then for: \figure |
| figure | `start` | The number to go on counting from. | a whole number, 1 or more | its counter goes on | — | no |
| figure | `label-style` | The style of its number or label. | a declared style's name | its element's own style | — | its style, then for: \figure |
| caption | `label-separator` | What stands between the caption's label and its text. | a String of at most 15 bytes with no control character: the text between its label and its text, as ": "; also on `\style` | `". "` | — | its style, then for: \caption |
| figure | `x` | Paints the figure further right without moving anything else. | a signed absolute Length: the figure is painted that far right of where layout places it, which it does not change | where layout places it | — | no |
| figure | `y` | Paints the figure further down without moving anything else. | a signed absolute Length: the figure is painted that far down from where layout places it, which it does not change | where layout places it | — | no |
<!-- options:end -->

A figure moves with its text and is numbered by its kind. A picture may stand alone.
You can also reserve a number before adding a picture. Both `\figure{}` and
`\figure{\caption{The river at dusk.}}` give **warning 4601** at the figure. The warning
allows export. A caption prints with its label, and an empty figure draws nothing and reserves
no picture space. Both keep their place in the counter and can be named by `\ref`. A figure with
no picture or caption has no placed line of its own for a page reference. A missing image file
is still an error.

```litryn
\figure(river){
\image("images/river.png", width: 3in, alt: "The river at dusk")
\caption{The river at dusk.}
}
As \ref(river) shows, the banks flood each spring.
```

#### Exact behaviour

**Figures** move with their text, caption and all, across columns and pages; there are no floats. An
`\image` in a page's body stays on its page instead
([PUBLISHING](PUBLISHING.md#figures-and-placed-images)). Each `kind` counts apart, labelled as
[Numbered elements](#8-writing-details) says; `numbering:` and `start:` are [counter
options](#numbering-logical-order-and-the-outline). A figure's style, its own or `for: \figure`,
sets its numbering, its wrap and [where it stands](#where-a-table-figure-or-equation-stands).
`anchor`, `span`, `align`, `x` and `y` place it as [anchored objects](#anchored-objects) are placed.

**Its body** holds at most one picture and at most one `\caption`, in either order, with only layout
whitespace and comments between them. A block as the body (`\verbatim`, a short frame) is not
implemented. The picture is never a page object; it is one of:

- a bare `\image("file", alt:, sha256:)` or an artwork's use, `\name(alt: "…")` or `\house.name`,
  with its inputs, [sized as placed pictures are](#image);
- a `\group`, holding what [a page's group](#group) holds: images, uses, drawn shapes, frames with
  their own text and the [lines between them](#lines-between-objects), arranged or not. Its `width`
  and `height` are the figure's size, both or neither, and with both it fits and clips what it holds;
- a drawn shape or a `returns: visual` call, drawn as [in text](#anchored-objects).

What an artwork draws left of or above its origin overhangs. A bare image or use takes `alt:`, its
size (`width` or `height`) and an image's `sha256:`; a group takes its box, `alt:` and a fit. An
image in a group, here or in text, may write the `alt:`; the group's own comes before it. PDF output gives `alt:` to readers; `alt: ""` marks decoration
([tagged profile](OUTPUT.md#tagged-pdf-profile)).

**The caption** is set and tagged above the picture when written before it and below when
written after, across its figure's column or the columns it spans. A caption of one line sits as
its figure does, at the start or the end if the figure's own `align` or its style's says so,
otherwise centred, as LaTeX sets a short caption; a longer one is an ordinary paragraph of its style. Its own `align`, or one in its
`style:` chain or a `for: \caption` style, places every line instead. A table's caption follows
its table's `align` alike. The caption is kept with the picture, takes `for: \caption` styles,
and its label and separator (`Figure 3. `, [built-in looks](#built-in-looks)) are read-only;
`label-separator` (`": "`) is written on the caption, its `style:` or a `for: \caption` style
([counters](#numbering-logical-order-and-the-outline)). A figure taller than
every column runs over its column's foot (3091).

##### Anchored objects

```litryn
A red can \group(width: 3mm, height: 3mm, alt: "Red can"){\can} marks the port side.

\group(width: 1.6in, height: 0.7in, alt: "The slipway mark", anchor: bottom, align: end){\buoy}
```

An object written in a text is anchored there and moves with it: a `\figure`, a `\table`, a bare
`\image`, an artwork's use, a drawn shape, a `returns: visual` call, or a `\group` holding what a
figure's picture holds, with both its `width` and `height` or neither. Its anchor line is the line
written after it. `anchor` says where it stands:

| `anchor` | Where it stands |
| --- | --- |
| `inline` | in its line, like a large letter: an object's default |
| `above` | on lines of its own where written, centred unless an `align`, its own or the text's round it, says otherwise: a figure's, table's and equation's default |
| `top`, `bottom` | at the top or foot of the column where its anchor line falls |
| `outside`, `inside` | in the page margin beside its anchor line: a margin note |
| `free` | from the left edge of its anchor line's column and that line's top, taking no room: a drawing on a paginate's page |

An anchored object takes the options it takes on a page and is drawn as in an artwork, but no `area`
or `layer`; a group's arrangement, transform and effects compose it as on a page
([PUBLISHING](PUBLISHING.md#processing-order)). A bare `\image` takes `alt`, `sha256`, `anchor`,
`align` and `span` as a group does. On lines of its own it stands across its column by its own
`align`, else [by the text round it](#where-a-table-figure-or-equation-stands), as a figure does. An
object anchored off its line stands alone on its lines: the text after it is a paragraph of its own, but for a margin note or a free object written
after text of its paragraph.

**An image's width as a share.** In text an `\image`'s `width` may be a percentage above 0% and at
most 100%: `width: 50%` is half the measure of the text it stands in, its height in proportion. That
measure is its column's, its lane's or its cell's, or that of the columns it spans, less the text's
indents and insets; in a margin, free or with a wrap it takes no indent, so its share is of the whole
column or cell. The picture follows the column when that changes. On a page a percentage is refused.

**In its line** its width is its advance, never stretched, tracked or scaled; its bottom stands on
the baseline and its line grows to hold it. Lines may break before and after it, by UAX #14's rule
for U+FFFC, which stands for it in PDF text and copied text. It stands in any text (a
heading's or caption's title holding its words alone), painted in each copy of repeated text and
turned with a turned cell. It takes no `align`, `span` or wrap.

**At the top or bottom** it is composed where written and keeps with its anchor line: both stand in
one column, or both go on and the column stands short. Its column's top objects stack at its top in
order and its bottom objects at its foot, each its space-after from what follows, a caption kept
beside its picture. Its space-before is dropped; a break before its anchor line comes before it. One
taller than every column runs over its column's foot, its anchor line going on in the next (3091).
In a list item it takes the item's measure, an item opening with
one has its marker on its first text line, and in a paragraph box it stands apart from the box.

**A margin note** (`outside` or `inside`, on a captionless figure or such a group) stands in the
page margin away from the spine or towards it ([which side](#inside-outside)), one `gutter` of its
frame from the frame's columns ([built-in looks](#built-in-looks)), its top at its anchor line's
top. Written on lines of its own or first in its paragraph, it is anchored to the first line of the
paragraph after it; first in a heading, to the heading's own. Written after text of its paragraph,
on the same source line or the next
(`… the river\group(anchor: outside, width: 20mm, height: 8mm){\post} bends …`), it stands in that
line, taking no room, follows that text, and goes with the text after it where a break falls just
before it. Spaces beside it are set as written, and the text either side is shaped as one between a
letter or digit and a letter, digit or closing punctuation, so kerning applies across it but no
ligature forms. A figure's id there is read on the line holding it. A margin note moves no text but
by its wrap. Notes in one margin stack in order, a gutter apart where they would meet, down to the
page's edge: they may reach into its bottom margin. One last in its text or its table cell stands
beside its own line. It stands beside its line from any text.

**A free object** (`free`, on a drawn shape, a group, a bare `\image`, an artwork's use or a
visual call) stands its top left at the left edge of the column its anchor line stands in and at
that line's top, and moves with that line; it takes no room, so no text moves for it but by its
wrap, which is none unless written: it stands in front of the text
(`\rectangle(anchor: free, x: 1in, y: -4mm, width: 2in, height: 1in, fill: sand)`). Its `x` and
`y` move it from there as a nudge does, so it may stand anywhere on its page, as
the editor's drawing tools write a shape drawn on a paginate's page. Its anchor line is a margin
note's: the first line of the paragraph after it when written on lines of its own or first in its
paragraph, the line holding it when written after text of its paragraph or in a heading (in that
line it takes no room, its text breaking and shaped as without it, and never splits its paragraph),
and its own line when written last in its text or its table cell. It stands from any text, its
column the one its anchor line's start stands in, whatever stretch of it a wrap leaves; on a page
its anchor line does not reach it stands at its own line. It takes no `align` or `span`. A note's
stands by its line in the note area; in repeated table rows it stands by the written row only. In a
turned cell, written after text, it stands upright from its line as set before the turn; written
first there it is refused as a margin note is (3155). On a path it stands from its line as set
before the line follows the path, and written first in a path's text it takes a line there, as a
margin note does.

**Spanning columns.** `span: all`, or a number of columns from 2, sets a figure with its caption, or
an object on its own lines, across that many columns of its frame from the first, as a paragraph's
`span` does: the text before it fills the columns above it, the text after those below, and `align`
places it within the width it spans. In a frame of one column it is its column.

**Nudges.** `x` and `y` move an anchored object's paint from where its anchor places it, layout
unchanged, so a nudge may reach past its line or margin. A figure's picture and caption, a table's
rows, rules, caption and repeated rows move together with their glyphs, carets and links; a
figure's shape or group takes no `x` or `y` of its own.

**Wraps.** An object anchored off its line takes the wrap options ([Text wrap](#text-wrap)); an
object in its line, a figure and a table take none, nor does a shape that a group there holds.

**Shapes, visual calls and uses in text.** A drawn shape written in text, as a figure's picture or
in a `\group` there, is drawn as an `\artwork` holding that shape alone and used in its place, at
its natural size (the far corner of its bounds from its origin), with a group's anchors, `align` and
`span`, its own options drawing it and its `x` and `y` nudging it (in a group's box, placing it):
`Lead \rectangle(width: 4mm, height: 2mm, fill: black) tail.` A `returns: visual` call is drawn
alike, as an artwork holding what its Lua builds, and takes no option of its own
([SCRIPTING](SCRIPTING.md#visual-results)). A `\group` is drawn whole, with all it holds:

```litryn
\figure{
  \group(arrange: row, gap: 15mm){
    \frame(read, width: 25mm, height: 12mm, inset: 2mm, stroke: black){Read it}
    \frame(check, width: 25mm, height: 12mm, inset: 2mm, stroke: black){Check it}
    \line(from: read, to: check, stroke: (end: arrow))
  }
  \caption{Reading a file}
}
```

The names of the objects in it are its own, so the same drawing can stand twice.

In headers, footers and artwork text a text command can draw an inline visual. Each copy shows the
same drawing. A later evaluation that changes what a call draws is problem 3313 at the call.
An artwork's use, `\cone(alt: "…")`, stands as a group
with no box holding it does, with `alt`, a size, its inputs and a group's anchors; `\cone()` ends
its name where text follows. Its frames' text is set in each copy, reading that page's fields. Tagged
PDF reads each object's `alt` as [OUTPUT](OUTPUT.md#tagged-pdf-profile) says. Editing an object in
its line is [EDITOR_APP's](EDITOR_APP.md#structure-on-the-page).

#### Refusals

Each is refused where written, at the option or value unless the table says otherwise.

| Problem | Code | When |
| --- | --- | --- |
| A figure's style setting text | 3058 | `for: \figure` setting text, paragraph or box properties other than `indent-next` and `align` |
| Invalid figure content | 3035 | a second picture or caption, text or another command where it stands; an empty group, or text of its own in one |
| A box on one side | 3062 | `width` or `height` alone on a group, or a fit, `content-align` or `clip` without both |
| Both `width` and `height` | 3013 | on a bare `\image` or a use, at the second |
| A picture with no size of its own | 3310 | an artwork or a drawn shape drawing nothing with both a width and a height (a straight line across or down: hold it in a `\group(width:, height:)`) |
| An anchor that places nothing | 3303 | a word its object does not take (`inline` or `free` on a figure; anything but `above` on a table) |
| A page position in text | 3304 | `area` or `layer` on an anchored object, `x` or `y` on a figure's drawn shape; on a figure's group or image they are unknown options |
| A block out of its site | 3320 | an object anchored off its line inside a formatting command |
| A wrap where none stands | 3120, 3308, 3351 | on an object in its line or an object a group there holds, a figure or a table: [Text wrap](#text-wrap) lists every wrap refusal |
| At a column's edge from a note | 3305 | `top` or `bottom` written in a footnote: set at its anchor line |
| **Not implemented**: at a column's edge from a cell | 3419 | <!-- refused 3419: \paginate(a){\table{\row{\cell{a\n\n\rectangle(width: 1in, height: 1in, fill: black, anchor: top)\n\nb} \| c}}} --> `top` or `bottom` written in a table's cell: set at its anchor line |
| **Not implemented**: top or bottom here | 3096 | <!-- refused 3096: \paginate(a){x\footnote{n}\n\n\rectangle(width: 1in, height: 1in, fill: black, anchor: top)\n\ny} --> in text with footnotes, a table's header or footer rows, split or spanning paragraphs or the baseline grid, in balanced columns, or in a shaped frame or on a path where it would move lines: at the object, set at its anchor line |
| A margin figure's caption | 3306 | a caption on a figure anchored `outside` or `inside` |
| A margin note off its page | 3107 | one that would leave its page: left out, marked where it would stand; or one last in its text or its table cell: beside its own line |
| `align` or `span` without its anchor | 3440 | on an object in its line, in a margin or free: they need `anchor: above`, `top` or `bottom`; left out |
| A `span` out of range | 3035 | anything but `none`, `all` or 2 or more columns |
| A use in repeated text | 3019 | an artwork's use holding text, in a page's repeated text |

### \table, \row, \cell

| Command | Options | Meaning |
| --- | --- | --- |
| `\table` + `\row` + `\cell` | `\table`: subject `id`, `column-widths, column-align, width, header-rows, footer-rows, cell-inset, fill, stroke, corner, alternate-fill, row-rule, column-rule, header-style, align, span, anchor, x, y, numbering, start, label-style, contents, style, space-before, space-after, keep-together, indent-next`; `\row`: `fill, stroke, min-height, style`; `\cell`: `span, row-span, fill, stroke, corner, inset, vertical-align, rotation, style`, text, paragraph and composition properties | Tables, numbered by themselves and captioned with `\caption`. |

<!-- options: table, row, cell -->
| Context | Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- | --- |
| table | `width` | How wide the table is. | a positive absolute Length, or a Ratio up to 100% of its column's measure | its column's measure | its column's measure, for a Ratio | no |
| table | `header-rows` | How many first rows are its header, repeated wherever the table goes on. | a whole number up to its rows' count, less its footer rows | `0` | — | no |
| table | `alternate-fill` | A paint behind every second row. | a paint, as a fill: the second, fourth and so on of its body rows, counted across breaks, under each row's own fill | `none` | — | no |
| table | `span` | How many of its frame's columns the table runs across. | `none`, `all` of its frame's columns or 2 or more of them from the first, its caption with it | `none` | — | no |
| table | `x` | Paints the table further right without moving anything else. | a signed absolute Length: its rows, rules, fills, cells' text and caption are painted that far right of where layout places it, which it does not change | `0in` | — | no |
| table | `y` | Paints the table further down without moving anything else. | a signed absolute Length: its rows, rules, fills, cells' text and caption are painted that far down from where layout places it, which it does not change | `0in` | — | no |
| table | `anchor` | Where the table stands: on lines of its own. | `above`, on its own lines where it is written; `inline`, `top`, `bottom`, `outside` and `inside` are not implemented | `above` | — | no |
| table | `cell-inset` | The space between the edges of each cell and its text. | a nonnegative absolute Length, or a record of `top`, `right`, `bottom`, `left` merging with the default | `(top: 2pt, right: 4pt, bottom: 2pt, left: 4pt)` | — | no |
| table | `align` | Where the table stands when it is narrower than its column. | `start`, `center`, `end`, `left`, `right`, `outside` or `inside` sets where a table narrower than its column stands. The last two follow the page side (LANGUAGE "Inside and outside") | `center` | — | its style, then for: \table, then the nearest element round it that says a place |
| table | `space-before` | The space above the table, or above its caption where that leads. | a nonnegative Length, absolute or in em of the table's font size; none at a column's top | what the space above it lacks of 6pt beside an edge that draws, else 0pt; a caption's own | em: its own font size | its style, then for: \table |
| table | `space-after` | The space below the table, or below its caption where that ends it. | a nonnegative Length, absolute or in em of the table's font size | 6pt beside an edge that draws, or the `space-after` in force there where that is more, else 0pt; a caption's own | em: its own font size | its style, then for: \table |
| table | `keep-together` | Keeps the table whole in one column where one holds it. | a Boolean: false lets it break where it stands; one that the next column does not hold either breaks all the same | `true` | — | its style, then for: \table, then the text around it |
| row | `min-height` | The least height of the row. | a nonnegative absolute Length | `0pt` | — | no |
| cell | `span` | How many columns the cell covers. | a whole number of columns from 1 | `1` | — | no |
| cell | `row-span` | How many rows the cell covers. | a whole number of rows from 1, its own first, within the table and within its header, body or footer rows | `1` | — | no |
| cell | `vertical-align` | Whether the text stands at the cell's top, middle or foot. | `top`, `center` or `bottom` within its row | `top` | — | no |
| cell | `rotation` | Turns the cell's text by quarter turns. | an Angle of 0deg, 90deg, 180deg or 270deg, counter-clockwise; at 90deg and 270deg the cell is the widest of its lines set unbroken, and its insets, deep | `0deg` | — | no |
| table | `row-rule` | A line between the rows. | a line between body rows: a paint or a line record; none when omitted | `none` | — | no |
| table | `column-rule` | A line between the columns. | a line between columns: a paint or a line record; none when omitted | `none` | — | no |
| table | `indent-next` | Whether the first line of the paragraph after it keeps its indent. | a Boolean: false where the paragraph directly after it takes no first indent it inherits (LANGUAGE §4); never inherited | `true` | — | its style, then for: \table |
| table | `numbering` | How it is numbered: a style such as `arabic` or `roman`, a format, or `none`. | a counter style's name, none, or a format such as "Table {n}" | `arabic` | — | its style, then for: \table |
| table | `start` | The number to go on counting from. | a whole number, 1 or more | its counter goes on | — | no |
| table | `label-style` | The style of its number or label. | a declared style's name | its element's own style | — | its style, then for: \table |
| table | `column-align` | Which side the text of each column's cells keeps to. | a list of one word for each column, or one alone for them all: the words a style's `align` takes; a cell's own `align`, its style's and its row's come first | as the text around the table | — | no |
| table | `column-widths` | The width of each column: a length, a share of the table, or `1fr` for a part of the rest. | a list of one width for each column, or one alone for them all: an absolute Length, a Ratio of the table's width, or parts of what the others leave, `1fr` | `1fr` for each column | ratio: the table's width | no |
| table | `footer-rows` | How many last rows are its footer, repeated wherever the table goes on. | a whole number up to its rows' count, less its header rows | `0` | — | no |
| table | `header-style` | The style of the header rows: their text, fill and line. | a declared style's name: the header rows' text, fill and stroke | bold, with a line below | — | no |
| table | `fill` | The paint behind the whole table. | a paint, as a frame's fill: behind the whole table | `none` | — | its style, then for: \table |
| table | `stroke` | The line round the whole table, or along the edges it names. | a box's line, as a frame's stroke, or a record of its edges: round the whole table | no line | — | its style, then for: \table |
| table | `corner` | How far the table's corners are rounded. | one radius, as a frame's corner, or a record of its corners | `0pt` | — | its style, then for: \table |
| row | `fill` | The paint behind the row's cells. | a paint, as a frame's fill: behind the row's cells, over the table's | the table's `alternate-fill`, or none | — | its style, then for: \row |
| row | `stroke` | The line round the row, or along the edges it names. | a line, or a record of its edges: `top` and `bottom` across the table, `left` and `right` at the row's ends | none; a line below the last header row | — | its style, then for: \row |
| cell | `fill` | The paint behind the cell's text. | a paint, as a frame's fill: behind the cell's text, over its row's | `none` | — | its style, then for: \cell |
| cell | `stroke` | The line round the cell, or along the edges it names. | a box's line, as a frame's stroke, or a record of its edges: round the cell | `none` | — | its style, then for: \cell |
| cell | `corner` | How far the cell's corners are rounded. | one radius, as a frame's corner, or a record of its corners | `0pt` | — | its style, then for: \cell |
| cell | `inset` | The space between the edges of the cell and its text. | a nonnegative absolute Length, or a record of `top`, `right`, `bottom` and `left`, merging with the table's `cell-inset` | the table's `cell-inset` | — | its style, then for: \cell |
<!-- options:end -->

A table sets text in rows and columns, repeating its header and footer rows where it breaks.

```litryn
\table(tides, column-widths: [16mm, 1fr, 1fr], column-align: [start, end, start], header-rows: 1){
  \row{Time | Height | Note}
  \row{06:12 | 2.4 m | High water}
  \row(fill: \tint(black, amount: 10%)){\cell(span: 2){Calm all morning} | 0.3 m}
  \caption{Readings at the outer wall.}
}
```

#### Exact behaviour

##### Tables

**Structure.** A table's body is code holding `\row`s and at most one `\caption`, before or after
them, one line of which sits as the table does ([figures](#figure-caption)). A row's body is its cells separated by `|`: a cell is its text, or one `\cell(…){…}` with only
layout spaces around it, whose body holds blocks. In a bare cell, `\blankline` can stand for its
one empty paragraph. Only a `|` written directly in a row's body
separates cells; `\|` writes one there. The rows give the number of columns, a `\cell(span: n)`
counting `n`; a row's cells stand in order in the columns no earlier row's `row-span` reaches into.
A cell holds any block content but a table; a `\block` with a paragraph box stands across the cell
inside its inset, the row as deep as the box.

**Options.** `column-widths` gives the width of each column, `1fr` when omitted: a length, a
percentage of the table's width, or `fr` parts of what the others leave (`fr` is a unit only here).
Widths are added as written and rounded once, so columns that come to the room they have fit it.
`column-align` gives the side the text of each column's cells keeps to, in the words of a style's
`align`; a cell takes that of the first column it stands in, unless its own `align`, its style's, a
`for: \cell` style's or its row's says another. Either is a list of one for each column, written
here or named (a `\let` list, a library's, `house.widths`, or a record's field), or one alone for
every column. The default `width` is less the table's start and end indents. `header-rows` and `footer-rows` count the first
and last rows, which repeat after every break. A row's `stroke` is its edges, drawn across the
table; a cell takes its paragraphs' text, paragraph and composition properties over its style's.

**Styles.** A row's style, or a header row's `header-style`, gives its cells text and paragraph
properties and the row its box; a table's `style` its cells' text, its box, its spaces and, with
`align`, [its place](#where-a-table-figure-or-equation-stands). `for: \table` and
`for: \row` style every table and row after their own `style:`; `for: \cell` styles every cell,
written, bare or a Lua row's bare value, over its row's, box included.

**Layout.** Columns resolve against the thread's narrowest column: the table's width, then each
length, then each percentage, then the `fr` columns share what is left. A table written wider than
that column is set as wide as it: a `width` is the column's, and columns that still add up to more
are narrowed in proportion, an `fr` column, for which nothing is left, as if it were written with an
even share of the table. A cell's text is set at its
width less its insets, its first paragraph's space before and last paragraph's space after giving
way to them. A row is as deep as its deepest cell or its `min-height`; a cell spanning rows stands
beside them, its fill and strokes covering them and row rules stopping at it, and its last row is at
least as deep as it reaches. A table paints behind its text: its fill, the rows' (each over its
alternate fill), the cells', then the rules and the strokes ([PUBLISHING](PUBLISHING.md#tables)).

**Space.** `space-before` and `space-after`, on the table, in its style or in `for: \table`, are the
space above and below the table with its caption, whatever its edges draw: `0pt` takes the built-in
6pt away. As between paragraphs, the space before adds to the space after of the text above it and
falls away at a column's top. Where the caption stands on that side the space is the caption's,
unless its own options or styles write one; the space between caption and rows stays. The spaces are
the table's alone: its cells' paragraphs take none of them, and one written for the text around the
table changes nothing but what [the built-in look](#built-in-looks) says.

**Breaking.** A table that fits in a column stays whole: where what stands above leaves it too
little room it opens the next column, with its caption and a heading that keeps with it. One that
the next column does not hold either breaks where it stands, between its rows, the first two body
rows kept together and the last two where there are four or more. Two such rows that the next column
does not hold together part after the last row that fits. `keep-together: false`, from the table,
its style or the text around it, lets it break between any rows; so does every table in a footnote.

Rows never split: a row that does not fit moves on with those after it. Header rows keep with the first body row, the last body row with the footer rows,
the rows a cell spans together, and a caption with the row beside it, never repeated. The header
rows repeat at the top of every later part and the footer rows below every earlier part's last row;
the repetitions are generated and grant no edit. Each part is drawn as a whole table, closed where
it breaks. A row taller than every column stands at a column's top and runs over its foot, and rows
that need more than any column part (3091); a part whose repeated rows leave its row no room in any
column stands without them (3089). Columns whose last text holds a table are not balanced.

**Turned cells.** `rotation` turns a cell counter-clockwise, its lines composed upright and turned
with their block. A quarter-turned cell's measure is its widest line set unbroken, so its lines
break only where written, and its row is at least that measure and its insets deep; its turned lines
must fit across the cell. Its links, text lines and pictures turn with it, repeated rows repeat it
turned, and tagged PDF reads it in its order.

**Numbers and Lua.** A table is numbered by itself with a figure's counter options; its caption
takes the label, read-only. Lua builds the same table with `doc.table`, `doc.row`, `doc.cell` and
`doc.fr(n)`: its text is generated and read-only except a cell body passed through `doc.forward`.
Editing a table is [EDITOR_APP's](EDITOR_APP.md#structure-on-the-page).

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| A blank line in a bare cell | 3322 | a cell of paragraphs is a `\cell` |
| Part out of place | 3321 | `\row` outside `\table`, `\cell` outside `\row`, `\caption` outside `\figure` or `\table` |
| Rows that do not agree | 3423 | a row whose cells, and the cells spanning into it, make another count, at the row |
| A span too large | 3035 | past an unsigned 32-bit count, or past its table or its header, body or footer rows, at the value |
| A wrong column width or alignment | 3035 | at it, or at the name of a list holding one; a list of more or fewer than the columns, at the list |
| Too wide | 3441 | wider than its column less its indents, at its first cell's text: [its columns are set narrower](#tables) |
| Another rotation | 3035 | not 0deg, 90deg, 180deg or 270deg, at the value |
| A wrap on a table | 3351 | |
| **Not implemented**: a table in a table | 3321 | <!-- refused 3321: \paginate(a){\table{\row{\cell{\table{\row{a \| b}}} \| c}}} --> [where blocks stand](#where-blocks-stand) |
| Repeated rows leave no room | 3089 | header rows, or header and footer rows, that leave a row no room in any column from there on, at that row: its part of the table stands without them |
| Turned text it cannot turn | 3155 | a list in a turned cell (at its item), or a margin note or free object first in a turned cell's paragraph (at the text after it); a quarter-turned cell holding a footnote's mark or a drop cap, in a spanning table or beside an object at a column's top or bottom (at its text); lines that do not fit across it: set upright |
| Lanes in a turned cell | 3083 | a split paragraph there, set as a plain paragraph |

### \contents

| Command | Options | Meaning |
| --- | --- | --- |
| `\contents` | subject `of`, `depth, page-numbers, style, indent-next` | A generated table of contents, or a list of figures or tables; `page-numbers` are on unless false. |

<!-- options: contents -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `indent-next` | Whether the first line of the paragraph after it keeps its indent. | a Boolean: false where the paragraph directly after it takes no first indent it inherits (LANGUAGE §4); never inherited | `true` | — | its style, then for: \contents |
| `of` | What it lists: `\heading`, `\table`, `\figure` or one kind of figure. | `\heading`, `\table`, `\figure` or one kind of figure, `\figure(kind: plate)`, the subject: what it lists | `\heading` | — | no |
| `depth` | The deepest level of heading it lists. | a whole number from 1 to 6: the deepest level of heading it lists | `6` | — | no |
| `page-numbers` | Whether each entry ends with its page number. | a Boolean: whether each entry ends with its page | `true` | — | no |
<!-- options:end -->

`\contents` generates a table of contents, or a list of figures or tables.

```litryn
\style(for: \contents(level: 1), font-weight: bold)
\contents(depth: 2)
\contents(\figure(kind: plate))
```

#### Exact behaviour

Its subject is what it lists, `\heading` by default; `depth` is 6 unless written. It ends the
paragraph before it and starts a new one, and generates one read-only paragraph per entry in logical
order ([the index](#numbering-logical-order-and-the-outline)): each heading of
level 1 to `depth` by its number and title, each table or figure by its number and caption ("Table 2
Boats at the quay.", or "Table 2"). It is resolved before layout, its text copied, never read as
markup. Unless `page-numbers: false` each entry ends with a tab and the page its target's first line is
on (a table's caption's when above its rows), settled as [page references](#link-ref) are; the
entries' one stop is `(at: end, align: end, leader: ". ")` unless a style sets `tab-stops`.

`for: \contents(level: n)` styles the entries of headings of level n: the heading's own level, the
number `\heading(level: n)` writes. Each property is the contents' own `style:`'s, else that of
`for: \contents(level: n)`, else that of `for: \contents`, else the built-in look's, the order
headings and lists take theirs in. The look's [indent](#indents) is 0.25in for each level below the
first level the contents lists, so a contents listing only levels 2 and 3 starts where the text
round it does. Tables and figures have no levels.

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| A subject it does not list | 3035 | anything but `\heading`, `\table`, `\figure` or `\figure(kind: …)` |
| `depth` out of place | 3035 | on tables or figures, which have no levels, or not a whole number from 1 to 6 |
| Block in inline text | 3321 | inside a formatting command |

### \footnote, \endnote, \endnotes

| Command | Options | Meaning |
| --- | --- | --- |
| `\footnote`, `\endnote` | subject `id`, `numbering, start, mark-style, label-style, style` | Notes at the bottom of the column, or collected where `\endnotes` stands. |
| `\endnotes` | — | Where the endnotes are collected. |

<!-- options: footnote, endnote -->
| Context | Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- | --- |
| footnote | `numbering` | How it is numbered: a style such as `arabic` or `roman`, or a format. | a counter style's name or a format such as "[{n}]": a footnote is always numbered | `arabic` | — | its style, then for: \footnote |
| footnote | `start` | The number to go on counting from. | a whole number, 1 or more | its counter goes on | — | no |
| footnote | `mark-style` | The style of the note's number where it stands in the text. | a declared style's name; also on `\style` | the text's own, raised | — | its style, then for: \footnote |
| endnote | `numbering` | How it is numbered: a style such as `arabic` or `roman`, a format, or `none`. | a counter style's name, none, or a format such as "[{n}]" | `arabic` | — | its style, then for: \endnote |
| endnote | `start` | The number to go on counting from. | a whole number, 1 or more | its counter goes on | — | no |
| endnote | `mark-style` | The style of the note's number where it stands in the text. | a declared style's name | the text's own, raised | — | its style, then for: \endnote |
| footnote | `label-style` | The style of its number or label. | a declared style's name | its element's own style | — | its style, then for: \footnote |
| endnote | `label-style` | The style of its number or label. | a declared style's name | its element's own style | — | its style, then for: \endnote |
<!-- options:end -->

`\footnote` sets a note at the foot of the column holding its mark; `\endnote` sets it where
`\endnotes` collects it.

```litryn
\paginate(footnote-rule: (length: column)){
The tide turned at six.\footnote{By the harbour clock.} The boats left.\endnote{Logbook, page 4.}

\endnotes
}
```

#### Exact behaviour

##### Notes

**Marks and bodies.** A note's mark, where it is written, is its label, generated and read-only, in
the surrounding text's style with `mark-style:` over it, raised as a [prose
superscript](#scripts-in-prose); its label where its body is set takes `label-style:`. A note's body holds [block content](#where-blocks-stand) but no
note, and takes its own styles, never the formatting around its mark.

**Numbers.** Footnotes and endnotes count apart in reading order
([counters](#numbering-logical-order-and-the-outline)). A footnote is always numbered; an endnote
may be unnumbered.

**Endnotes.** `\endnotes` ends the paragraph before it and starts a new one, and sets the endnotes
of its own text written before it (since the previous `\endnotes`) in order, each after its label
hanging in an item's step. In PDF they are a list of labelled items.

**Footnotes.** A footnote is set at the foot of the column holding its mark, after its label, in
that column's footnote area, in mark order, each paragraph without space before or after or
`keep-with-next`.
The area's `footnote-space:` and `footnote-rule:` come from the text's owner, part by part from
`\document`'s; the rule is drawn over every column's area, and not for a mark in a paragraph box. A
note takes styles but no box. Notes are set at the thread's narrowest column's measure, never on the
baseline grid.

The text gives way: a line holding marks stands only where it, all its notes' lines but the last
note's, and that note's first lines fit above the column's foot with what the area holds. The last
note's other lines follow while they fit, but never take the room of text that must share the column
with the mark's line: the lines a heading is kept with, those `orphans` asks for, a paragraph kept
together, a drop cap's lines, a table's header row and the row under it. The rest is carried to the
next column's foot before that column's own notes, so a note's first line shares its mark's column.
Only where a line, or lines that must share a column, need more with these note lines than any
column holds, as far as the next frame's or page's first, do they stand at a column's top with as
many note lines below them as fit, the others, a later note's first line among them, carried.
A note parts where its `orphans`, `widows` and `keep-together` let a paragraph part, so one
of three lines stays whole unless they say otherwise; where the line and what its notes' keeps ask
for are more than half a column, or the line opens one, the keeps give way. A note carried past a
paginate's last page adds pages; past a story's last frame it is overset, and an overset story sets
no note.

A footnote stands in a story's or paginate's text, or in a frame's own, set at that frame's foot. A
table row places its cells' notes as a line does, moving on with them; a cell spanning rows places
its notes when its last row is set; a repeated header row shows its marks, its notes once. A split
paragraph's lines in a column are one part, its notes in that area. A span band holds no area: a
spanning paragraph's or table's notes go to the foot of the first column under it, and a band a span
closes holds its own at its foot. In a note, a drop
cap's lines and a split paragraph's lanes stay together in one area, carried whole, and a note
shorter than its cap takes the cap's lines. An empty note holds one line as deep as its label's.
Editing notes is [EDITOR_APP's](EDITOR_APP.md#structure-on-the-page).

Not implemented: numbering by the page a mark is set on (`reset-at: page`, 3171), and endnotes
collected from another text. <!-- refused 3171: \style(for: \footnote, numbering: arabic, reset-at: page)\n\paginate(a){x\footnote{n}} -->

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| An unnumbered footnote | 2008 | numbering `none`, at the note: numbered as by default |
| An endnote not collected | 2004 | no `\endnotes` after it in its own text, at the note; blocks output |
| A footnote area out of form | 3366 | a `footnote-rule:` or `footnote-space:` out of range, where written |
| A box on a note | 3367 | a `fill`, `stroke`, `corner`, `inset` or `box-width` reaching a note, at that option |
| A note in a note | 3321 | where it stands |
| A footnote in a footnote, where a call makes one of the two | 3301 | at the inner one, or the call that makes it, which stands as its bytes |
| A note out of its area | 3090 | a break or span in a footnote, at the paragraph: set as a plain paragraph |
| **Not implemented**: a table in a footnote | 3418 | <!-- refused 3418: \paginate(a){x\footnote{\table{\row{a \| b}}}} --> at the paragraph: its cells set as plain paragraphs of the note, one under another |
| A note no column has room for | 3091 | a line of a note taller than every column, at the note: it runs over its column's foot |
| A footnote in repeated text | 3321 | in a page's repeated text, at the note |
| Block in inline text | 3321 | `\endnotes` inside a formatting command |

### \space, \newline, \tab, \nobreak, \blankline, \break

| Command | Options | Meaning |
| --- | --- | --- |
| `\space` | subject `kind` | An explicit space: `thin, hair, em, en, digit`; with no kind, a word space. |
| `\newline`, `\tab`, `\nobreak{…}` | — | A forced line break, a tab character, text kept on one line (also the non-breaking space). |
| `\blankline` | — | An empty paragraph kept in the text. |
| `\break` | subject `kind` | The next paragraph starts in the next `column`, `frame`, `page`, or on the next `left` or `right` page; with no kind, a page. |

<!-- options: space -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `kind` | How wide the space is. | thin, hair, em, en or digit, the subject: one explicit space of that width | a word space, U+0020 | — | no |
<!-- options:end -->

<!-- options: break -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `kind` | Where the next paragraph starts. | column, frame, page, left or right, the subject: where the next paragraph starts (left and right with a binding) | `page` | — | no |
<!-- options:end -->

The text atoms write what typing cannot.

```litryn
\paginate{
Ten\space(thin)000 tonnes, \nobreak{10 mm} of rain, 6\nobreak{ }p.m.\newline
Tide\tab Height

\blankline

\break(page)

The second part starts on a page of its own.
}
```

#### Exact behaviour

`\space` is one word space written explicitly, which the source's own spacing does not merge away
([EDITING](EDITING.md#literal-spaces)). Unicode spaces typed directly are kept, and ordinary spaces
beside `\space`, `\tab` and `\newline` merge into them. U+0085, U+2028 and U+2029 in a text end the
line where they stand, as `\newline` does, and stay in the source as they are; in maths and in a
list's marker each is a space. `\blankline` is one line high and draws nothing. An atom takes no
body: `()` ends its name before text (`\tab()x`), and `{}` after one is the takes-no-body problem.

`\break` stands between paragraphs, as `\blankline` does, and draws nothing: the paragraph after it
starts where its kind says, whatever its own style's `break-before` says, and the paragraph before
it ends there. Written inside a paragraph it ends that paragraph, and its text after it is the next
one; in a table's cell it does only that. A `column` break in a frame's last column, or in a frame of
one column, goes to the next frame, as `break-before: column` does; a `frame` break goes to the next
frame of the text, or for a paginate to its next page; `left` and `right` add a blank page where the
next page has the other side, and a break the current position already satisfies does nothing
([breaks and sides](#breaks-and-sides)). It is a style's `break-before` for one place: a chapter's
style keeps its own. Ctrl+Enter writes `\break(page)` in the editor and Ctrl+Shift+Enter
`\break(column)` ([EDITOR_GUIDE](EDITOR_GUIDE.md)).

`\nobreak{…}` keeps its [inline text](#inline-and-paragraph-scope) on one line, so
`6\nobreak{ }p.m.` is a non-breaking space whose space still stretches. It removes only the breaks
strictly inside its body: a break between two of its characters, or at one of its spaces, where a
line would end in that space, and an automatic hyphen within it. Its edges stay as they are
without it, each alike: `\nobreak{abc}—def` may break before the dash as `abc—\nobreak{def}` may
after it, and a space, a slash or a note's mark beside the body keeps its break. `\-` is a discretionary
hyphen: a break whether or not the paragraph hyphenates, shown as a hyphen only at a line's end; a
word holding one breaks only there, at the automatic hyphen penalty.

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| A space of no kind | 19 | `\space` with a word other than `thin`, `hair`, `em`, `en` or `digit` |
| A body on an atom | 16 | text in the braces after `\newline`, `\tab`, `\blankline`, `\break`, `\page-number` or `\page-count` |
| A break of no kind | 3035 | `\break` with a word other than `column`, `frame`, `page`, `left` or `right`, at the word |
| A break in a header or footer | 3321 | any kind of `\break` in the text of one, at the break |
| A side break without sides | 3700 | `\break(left)` or `\break(right)` in a document with no `binding`, at the word |

### \page-number, \page-count

| Command | Options | Meaning |
| --- | --- | --- |
| `\page-number`, `\page-count` | — | The label of the page the text is on, and of the last page. |

`\page-number` and `\page-count` write the label of their page and of the last page, usually in a
decoration.

```litryn
\artwork(folio){
  \frame(x: 18mm, y: 200mm, width: 40mm, height: 6mm){Page \page-number of \page-count}
}
\paginate(decorations: folio){The text.}
```

#### Exact behaviour

They are generated text, the label with its [page numbering](#paginate)'s prefix and style. In
repeated text (a decoration's, an artwork use's) they read the page it is painted on. In a text
owner's own text they settle like [page references](#link-ref). A page numbered `none` has no label,
so in repeated text its field is empty. There is no file-name field (P10); [`\today`](#today) writes
a date. Lua writes them with `doc.page_number()` and `doc.page_count()`.

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| A page with no number | 2009 | read in a text owner's own text from a page numbered `none`: shows `?` |
| Page references unsettled | 3077 | not settled after four compositions, at the first in source order; blocks output |

### \today

| Command | Options | Meaning |
| --- | --- | --- |
| `\today` | `format` | A date: the document's `date:`, or the date given to the composition, in the text's language. |

<!-- options: today -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `format` | How the date is written, such as "{day} {month} {year}". | a String: the date as its parts, {day}, {day:nn}, {month}, {month:nn} and {year}, with {{ and }} a brace (LANGUAGE "\today"), at most 64 bytes | the long date of its text's language | — | no |
<!-- options:end -->

`\today` writes a date, in the long form of its text's language unless a format gives its parts.

```litryn
\document(date: "2026-12-14")
\paginate(letter){
London, \today

\format(language: da){København, \today}

Minutes of \today(format: "{month} {year}")
}
```

This prints "London, December 14, 2026", "København, 14. december 2026" and "Minutes of December
2026".

#### Exact behaviour

- **The date.** `\today` prints the document's `date:`, or, where none is written, the date given to
  the composition: `litryn compile --date 2026-12-14`, else the day `SOURCE_DATE_EPOCH` falls on
  (UTC), else today where it runs; in the editor, the day the document was opened, kept until it is
  opened again, so nothing changes under typing. A document without `\today` composes the same
  whatever the date (P10). Years are Gregorian.
- **The language.** Its text's `language:` chooses the long form and the month names, from the
  Unicode CLDR data the release holds for about eighty languages: the closest one holding names,
  subtags dropped from the end (`de-1996` is German, `en-gb` British English; `sh` is read as
  Serbian, `no` as Norwegian Bokmål). In a language with none it prints `2026-12-14`, and `{month}`
  is the month's number.
- **The format.** A String of at most 64 bytes: `{day}` and `{day:nn}` (two digits), `{month}` (its
  name) and `{month:nn}`, `{year}`, and `{{` and `}}` for a brace, as a
  [numbering format](#numbering-logical-order-and-the-outline) writes them. A month is named as the
  language names it in a date with its day where the format holds `{day}`, and alone otherwise
  ("14. prosince 2026", "prosinec 2026").
- It is generated text, read-only on the page, a field of its line as `\page-number` is. Lua writes
  it with `doc.today()` or `doc.today("{month} {year}")`; a script cannot read the date as a value.

#### Refusals

| Problem | Code | When |
| --- | --- | --- |
| A date that is not one | 3433 | `date:` that is not `"YYYY-MM-DD"` naming a real day, at the value |
| A page image description containing U+0000 | 3434 | at the `alt` value |
| A format naming no part of a date | 3035 | a placeholder it does not take, a brace unpaired, or longer than 64 bytes, at the value |
| No date given | 3035 | a host that gives the composition no date, at the call; `litryn compile` and the editor always give one |

## 9. Scripting

Lua is the scripting language. A command implemented in Lua is declared with `\command`: its
signature is Litryn, read without running anything; its braces hold Lua.

### \command

| Command | Options | Meaning |
| --- | --- | --- |
| `\command` | subject `name`, `inputs, subject, value, takes, returns`; Lua in braces | A native value function (`value:`), or a command implemented in Lua. |

<!-- options: command -->
| Option | Meaning | Takes | Default | Basis | Inherits |
| --- | --- | --- | --- | --- | --- |
| `name` | The name the command is written by. | a name, the subject: what is written as the command | required: its name | — | no |
| `inputs` | What can be set each time the command is written, each with its default or its type. | a record of the command's inputs, each a name and its default, or its type where it has none (LANGUAGE §3) | `()` | — | no |
| `subject` | The input that is written first, without its name. | one of its inputs: the one written first without its name | none | — | no |
| `takes` | The text in braces that it takes: within a line, whole paragraphs, or none. | inline, blocks or none: the text in braces it takes, `body` in its Lua | `none` | — | no |
| `returns` | What it makes: words in a line, paragraphs, a drawing or a value. | inline, blocks, visual, or a value's type (length, percentage, angle, number, integer, string, boolean, symbol, color, paint, geometry or list): what it makes, and so where it is written | `inline` | — | no |
| `value` | What it stands for, worked out from its inputs, such as `n * 4.5mm`. | an expression over its inputs, `n * 4.5mm`: what the command is, worked out without Lua | required without Lua in braces | — | no |
<!-- options:end -->

`\command` declares a command: a value Litryn computes, or Lua.

```litryn
\command(measured, inputs: (depth: string), subject: depth, takes: inline){
  doc.strong{ doc.forward(body), doc.text(" (" .. depth .. ")") }
}
\command(gutter, inputs: (n: 1), subject: n, value: n * 4.5mm)

\paginate{
  The tide reached \measured("2.4 m"){the outer wall} at six.
}
```

#### Exact behaviour

**Signature.** `inputs:` uses the shared grammar (§3); `subject:` names the input written first
without its name. `takes: inline | blocks | none` (`none` by default) is the body it takes, `body`
in its Lua. `returns:` is what it produces: `inline` (the default), `blocks`, `visual`, or a value
type (`length`, `color`, `string`, …), which lets it stand in option values. The result's kind
decides where a call may stand before anything runs, and completion and option errors work before
trust.

**Native value functions need no Lua**: `\gutter(2)` computes its `value:` from its inputs in
Litryn and needs no trust ([SCRIPTING](SCRIPTING.md#native-value-functions)).

**The braces hold Lua**, the engine's Lua 5.1, read with Lua's own rules. Inputs are local
variables, hyphens read as underscores (`font-size` is `font_size`), and the call's body is `body`.
Code that is one
Lua expression returns it; otherwise it uses `return`. Units are constants, `mm`, `pt`, `cm`, `pc`,
`em` and `inch`, so `3 * mm` is an exact length; a plain Lua number meeting a length is first made
the nearest decimal with nine fractional digits (§12 "Values").

**Results.** `doc` has one constructor per built-in command, options by name with hyphens as
underscores and `body` for the body (`doc.heading{level = 2, body = "Method"}`), and `doc.text`,
`doc.forward` (the author's own text, which stays editable), `doc.show` (a value as text) and
`doc.fr(n)`. A returned string is plain text, never markup, and generated text is read-only. A
command returning a value stands where a value of its kind is read: a
number, length, percentage or angle in any field, a Content option and a style; a colour or paint in
a colour or paint field; any kind in a `\let` and an artwork's input, read as what Lua returns
written there (a string a quoted string, a word or a name, so a list or outline by its `\let` name,
`return 'beat'`; a table or `'#0a0ac8'` an RGB colour). Its arguments are values no Lua computes. Not implemented:
another kind than a number's in a Content option, a style or a field other than a colour or paint
field. <!-- refused 3035: \command(side, returns: symbol){return "center"}\n\paginate(a){\block(align: \side){x}} --> [SCRIPTING](SCRIPTING.md#lua-valued-options) says when each runs.

**Where scripts live.** `\command` declarations stand in the document or a `.litryn` library
(`\tide.round`); one root `\lua{…}` holds shared helper functions.

**Trust.** A document holding Lua composes before it is trusted, each call standing in, marked as
needing trust. Trust is the person's, given in the editor or to `litryn compile --evaluate`, never
the document's, and bound to a hash of every Lua body the document reaches, its included files' and
libraries' too: any change asks again ([SCRIPTING](SCRIPTING.md#trust)). Opening never runs code; an
untrusted document is not output.

**Determinism.** Scripts have no file, network or clock access, and no random numbers. Lengths and
percentages reach Lua as exact quantities, numbers as Lua numbers; `pairs` iterates in sorted key
order; the maths and number-formatting functions are pinned. Limits count Lua instructions and
memory, never time, and each call runs in a fresh environment, so the same inputs always give the
same output.

**Reserved names.** The built-in commands' names and `index`, `cite`, `bibliography` and `glossary`,
set aside for planned commands, are one list: no `\command`, `\artwork` or outline `\let` takes a
name from it.

#### Commands and explicit computation

A declared command means what its declaration says, never a schema fixed when the source is read;
[SCRIPTING](SCRIPTING.md) defines signatures, constructors, quotas, outcomes and provenance. Only a
forwarded input can be edited on the page. An element without an id, and a group, image or drawn
shape, have names no source can spell in the editor and SDK
([PUBLISHING](PUBLISHING.md#paginate-and-page-order)).

#### Refusals

Each is at the call unless the table says otherwise.

| Problem | Code | When |
| --- | --- | --- |
| Unknown command | 2005, 3036 | a call to no built-in or declared command; a built-in one standing where it cannot is 3321 |
| A call its signature refuses | 3038 | an input of another kind, a missing one, or a body it does not take or lacks; an option it does not declare is 3018, at that option |
| A value of another kind | 3037 | a command in an option giving no value of its kind, or a result of another kind than its `returns:` |
| A script that failed | 3199 | an error before it gave its result, or none or more than one given; in a library's command, its library's `\lua` failing too |
| A script at a limit | 3435 | the first call of a command to go past a [limit](#limits) of one call. No call of that command after it is run: each stands in as it does, without a problem of its own ([SCRIPTING](SCRIPTING.md#limits-of-one-call)) |
| Not a visual | 3270 | a `returns: visual` command whose Lua returns none |
| A visual drawn differently | 3313 | a call whose Lua draws something else on a later run |
| A list or record written out | 3274 | where a value is declared or an input given: Lua names a `\let` value |
| Arguments Lua would compute | 3197 | an argument of a Lua-valued call that is no value known before layout |
| A library's value from Lua | 3200 | in a library's own value |
| Needs trust | 3198, 4010 | a Lua value before trust: refused by `litryn compile`, a stand-in with a warning in the editor |
| A bad declaration | 3420 | an input named like a Lua keyword, `body`, `doc` or a unit, two inputs alike with hyphens as underscores, more than 128 inputs, a `value:` nested past [its limit](#limits), or a `\command` with a reserved name: at the declaration |
| A declaration out of form | 3430 | an option `\command` does not take, a `value:` beside Lua, or neither Lua nor a `value:`: at the part in error |
| A reserved name | 3048 | an `\artwork` or outline `\let` named from the reserved list |
| A name taken | 3168 | a `\command` named like another declaration |

### \lua

| Command | Options | Meaning |
| --- | --- | --- |
| `\lua` | Lua in braces | Shared Lua helper functions for `\command` bodies. |

`\lua{…}` at the file's root holds the helper functions declared commands share; it returns no
value, and a document has at most one.

| Problem | Code | When |
| --- | --- | --- |
| Not at the root | 3321, 3040 | a `\lua{…}` in a body (3321) or as an option's value (3040), never run |
| A second root `\lua` | 3008 | at the second, which is left out |
| Helpers that fail | 3444 | at the `\lua`, which does not compile, stops with an error, goes past a limit of one call or gives a result; no call that needs Lua is run, and each in text stands as its bytes without a problem of its own |
| Options on `\lua` | 14 | anything in parentheses |
| An unclosed Lua string | 15 | at its end |

### Value admission by consumer

| Where | Admits |
| --- | --- |
| `\document`'s options | the values, records and quantities each option's row lists; Lua there is refused without running |
| A `\style`'s properties | the values each property's row lists, written out or as exact arithmetic; nothing else computed |
| A declared command's arguments, a library's too | the values its signature declares, text as the author's Content, and for colour, paint, outline and list inputs the calling document's names ([SCRIPTING](SCRIPTING.md#declarations)) |
| A call whose value comes from Lua | what [**Results**](#command) lists, run once the document is trusted, its arguments values no Lua computes ([SCRIPTING](SCRIPTING.md#lua-valued-options)) |
| The root `\lua{…}` | at most one, holding helper functions; it returns no value |
| `\lua{…}` in text or a body | refused: text is generated through declared commands |
| A Lua site run explicitly | a number, quantity, string or generated Content, through SCRIPTING's bounded interface; reading the source never runs it |

## 10. Language versus GUI

| In the language (live, whole, reproducible) | In the GUI (copies and one-time actions that write source) |
| --- | --- |
| Styles, values, artworks, decorations, layer order | Master pages, presets, starter files |
| Page settings of a paginate | Page setup dialog, smart reflow of designed pages |
| `arrange`, `fit` relationships | Align once, distribute once, fit once |
| Clip and mask geometry | Crop tool, mask tool |
| Story routes (`through`) | Threading tool, add-pages-and-thread |
| Non-printing layers (`non-printing`) | Show/hide/lock layers, selection, zoom, pasteboard; export presets (PDF standard, marks, bleed, compression, page range) |
| Captured image bytes | Photo adjustments (they capture a new image) |
| The source | The Litryn release used to compile it (bundled fonts, hyphenation patterns, shaping data), chosen like a LaTeX compiler |

## 11. Parity check

| InDesign / Affinity capability | Expressed by |
| --- | --- |
| Free-form layout, any frame count per page | `\page` visual tree |
| Threaded text across pages; single text frames | `\story(through:)`; `\frame(…){text}` |
| Primary text frame + smart reflow | `\paginate` for flow documents; GUI smart reflow for designed ones |
| Master pages, first-page variants | GUI copy + decorations with `first`, `left`, `right`, `rest` |
| Facing pages, inside/outside margins, slug | `binding`, `first-page`, `margin: (inside:, outside:)`, `slug` |
| Spreads of any page count, gatefolds, mixed sizes, art across the spine | `\spread` with visual children |
| Non-rectangular text frames | `\frame(shape:)` |
| Type on a path, its options, threaded | `\frame(along:)`, `path-…` options |
| Frame columns, inset, fill and stroke, vertical justification, column rules, first baseline | `columns`, `inset`, `fill`, `stroke`, `vertical-align`, `column-rule`, `first-baseline` |
| Auto-size frames (columns that grow not implemented) | <!-- refused 3176: \page(p, width: 4in, height: 4in){\frame(x: 0in, y: 0in, width: 2in, columns: 2){x}} --> omitted `width` or `height`, `grow` |
| Baseline grid | `baseline-grid`, `baseline-grid-align` |
| Anchored objects (inline, above line, custom), margin notes, objects spanning columns | [`anchor`, `span`, `align`](#anchored-objects) |
| Span and split columns | `span`, `split` |
| Text wrap: bounding box, contour, sides, jump object, jump column | `wrap`, `wrap-gap`, `wrap-side` |
| Graphic frames, crop, fit content | `\group(width, height, fit, clip)` |
| Placed PDF and SVG (AI and PSD not implemented); page and crop box | <!-- refused 3021: \page(p, width: 4in, height: 4in){\image("a.psd", x: 0in, y: 0in)} --> `\image(pdf-page:, pdf-box:)` |
| Pen tool paths, compound paths, pathfinder | `\path` segments, `\union`/`\intersect`/`\subtract` |
| Strokes and stroke styles: dashes, caps, joins, alignment, arrowheads | line values, `stroke: (paint:, width:, dash:, cap:, join:, position:, start:, end:)`, named with `\let` |
| Gradients, tints, overprint | `\linear-gradient`, `\radial-gradient`, `\tint`, `overprint` |
| Opacity, blend modes, drop shadow, glow, feather | `\group` options |
| Layers (order, print/non-print) | `layers`, `layer`, `non-printing` |
| Paragraph, character and object styles; based on | `\style` with `base`, `for` |
| Paragraph rules, shading, borders; drop caps; tabs and leaders | the paragraph box (`fill`, `stroke` with edges, `corner`, `inset`, `box-width`), `\block`, `tab-stops` |
| OpenType features, tracking, scaling, baseline shift, condensed faces | character properties, `font-width` |
| Justification settings, hyphenation settings and exceptions, keep options | range records, paragraph properties, `\document(hyphenate-exceptions:)` |
| CMYK, spot, Lab, grey; [Black], [Paper], [Registration]; swatches | colour records, built-in colours, `\let` |
| Running heads, page numbers, page count, custom text variables | `\ref(\heading(level: 1), show: title)`, fields, `\let` strings written as `\name` |
| TOC, lists of figures, cross-references, numbered lists and headings | `\contents`, `\ref`, counter options |
| Footnotes and endnotes, footnote symbols | `\footnote`, `\endnote`, `\endnotes`, `numbering: symbols` |
| Tables: header and footer rows, spans, fills, rules by edge (booktabs), cell strokes, row heights, captions above or below, breaking | `\table`, `\row`, `\cell`, `\caption` |
| Books | `\include` |
| Bookmarks, tags, metadata | headings, structure, `alt`, `\document` metadata |
| PDF/X, marks, bleed, compression | export presets of the editor and `litryn compile` (tool settings) |
| Index, citations, conditional text, GREP and nested styles, data merge, live captions; separate fill/stroke/text opacity, inner shadow, bevel, directional feather, gradient midpoints, colourising greyscale images | **Not implemented** | <!-- refused 2005: \paginate(a){\index{term}} -->

Beyond InDesign and Affinity, deliberately: maths (`\( … \)`, `\equation`), automatic numbering
formats, `\verb` and `\verbatim`.

## 12. Rules

**Values.**
- Strings are `"…"` with the escapes `\"`, `\\`, `\n`, `\t` and `\u{…}` (a Unicode code point in hexadecimal); nothing else in a string is special.
- Numbers are digits with an optional fraction (`2.5`), with no exponent; a leading `-` is a sign. Quantities have their unit attached: lengths (`15mm`; `mm`, `cm`, `in`, `pt`, `pc`, `em`), percentages (`50%`), angles (`8deg`), and `fr` shares in table column widths. A number written without its unit where a length belongs (`height: 2`) is problem 3331, and a unit no value has (`2i`) 3332, each at the value, which stands in as any value in error does: the option is left out.
- Quantities are exact rationals, as in the engine's quantity contract; rounding happens once, at layout. A length that arithmetic leaves with a longer fraction is the nearest 2⁻³² of an inch (of an em), and none is longer than 4096in or 4096em either way (3033).
- Operators: `*` and `/` bind before `+` and `-`; a binary `+` or `-` needs spaces around it; parentheses group. A length plus or minus a length is a length; a length times or divided by a number is a length; a length divided by a length is a number; a percentage times a length is a length; numbers combine as usual. Anything else is a type error.
- A parenthesised value with a `name:` at its top level is a record; otherwise it is grouping, `(a + b) * 2`. `()` is the empty record. Lists `[a, b]` allow a trailing comma; where an option takes a list, one item may stand alone ([Lists](#values)). Symbols (`cover`), `true`, `false` and `none` are bare words, and a call `\name(…)` is a value where an option takes one. A call whose result is a quantity is also an operand of arithmetic, `\gutter(2) + 1mm`, and its arguments may name shared values or call further, as deep as the source nests them.
- A literal group `[[…]]` is recognised only as a body (directly after a command name or its options) or as an option value; in prose `[[` is ordinary text. In a value `[[` always opens a literal group, so a list whose first element is a list is written with a space: `[ [1, 2], [3] ]`.
- In Lua, lengths and percentages are exact quantity objects. A plain Lua number combined with a quantity is first converted to the nearest decimal with nine fractional digits, a tie going to the even last digit, so `(180 - 10) / 3 * mm` gives the same length everywhere.

**Records and lines.** Records hold values whose parts mean nothing alone (colours, points) and edges, corners, lines and ranges. A colour or a point is one value, and so is a list. Every other record merges by name with the one it overrides, a style's or a built-in value: write out what a short form stands for, then merge by name. A length is every side or corner, a bare paint is `(paint: …)`, and a line for the whole box is that line on each of its four edges; a name not written keeps the value under it, and `0` or `none` takes it away. So `shadow: (blur: 3mm)` changes only the blur and `word-spacing: (max: 150%)` only the widest word space; over a style's `stroke: (paint: black, width: 2pt)`, `stroke: rust` is a 2pt rust box and `stroke: (top: rust)` a 2pt black box with a rust top; over `stroke: (bottom: (paint: black, width: 2pt))`, `stroke: rust` is a rust box 2pt at the bottom and 1pt elsewhere. A line is a paint, or a record of `paint`, `width`, `dash`, `cap`, `join`, `position`, `start`, `end`, `offset` and `skip`; each line option lists the parts it accepts, and a bare paint is `(paint: …)`. On a box (a frame, shape, table, row, cell or the paragraph box), `stroke` may also be an edge record `(top:, bottom:, left:, right:)` whose edges are lines; paragraph rules are edges of the paragraph box.

**Option classes.** Every option is a *property* (styles may set it, and the cascade resolves it), *identifying* (it selects the element in `for:` and is written on the element: `\heading(level)`, `\list(kind, level)`, `\figure(kind)`) or *element-only* (identity, structure, placement and content: `id`, `x`, `y`, `width`, `height`, `area`, `through`, `anchor`, `alt`, `layer`, `file`, `start`, `header-rows`, …). The reference marks each option. A style that sets an identifying or element-only option is an error.

**Tokens** ([FRONTEND](FRONTEND.md#grammar) owns their exact form). A command name is letters, digits and hyphens, starting with a letter; a hyphen continues it only when a letter or digit follows. Dotted segments qualify a name (`house.body`, `\tide.round`) or read a record field (`card.width`). Options attach only directly after the name: in `\ref(wall) (above)` the second parenthesis is text. At most one body follows the name or options. Before its `{`, spaces and tabs may surround at most one line ending (LF, CRLF or CR). These bytes stay in the source and produce no text. A blank line or a comment ends the command. A literal opener must touch the name or options. After the body the surrounding text resumes. Ordinary spaces next to `\tab`, `\newline` or `\space` merge into it; next to any other command they are kept. Parentheses hold options and braces hold content. A command written without options or a body ends at a space, punctuation or a line end; before a letter, a digit, `(`, a hyphen that a letter or digit follows, or a dot that a letter follows, it ends with
empty options `()` (the editor writes them before any hyphen, which typing could extend, and keeps a sentence's dot bare, `\tab.`, ending the name before it when a letter comes after it): `\page-number()th`, `\page-number()(draft)`. `()` is accepted after any command and means nothing (`\strong(){word}` is `\strong{word}`); after a command whose options are required it is that command's missing-option problem. `{}` is always a body: after a command that takes none it is the takes-no-body problem, and on a content command it formats nothing. Escapes: `\\`, `\{`, `\}`, `\^`, `\_` and `\|` write those characters; `\(` starts inline maths and `\)` ends it; `\-` is a discretionary hyphen; `\--` writes two hyphens; a backslash before any other punctuation writes it.

**Names in use.** A declared name written as a command uses it. An artwork is placed: `\tag(x: 5mm){Methods}`, with a use's options (`id`, `x`, `y`, `anchor`, `layer`, `style`, `alt` and the wrap options) and the artwork's inputs, its body shown at `\body`. A `\let` string or number is shown as text: `\edition`. A `\let` outline is drawn, with placement and paint options only: `\badge(x: 5mm, fill: sand)`; it joins a `\union`, `\intersect` or `\subtract` the same way. A `\command` is called. A value of any other kind written as a command is an error. In option values names stay bare, `fill: rust`, `decorations: [folio]`, and a call is written only to give inputs: `[\header(tone: rust){Results}]`.

**Bodies.** Each command's body is one kind:
- blocks (paragraphs and block commands): the text owners `\paginate`, `\story` and a frame with its own text; the block containers `\block`, `\align`, `\item`, `\quote`, `\footnote`, `\endnote` and `\cell`. Every body of blocks admits the same block content, a `\heading` in an item, a cell or a note included (set there, and in the contents, outline and bookmarks as anywhere);
- inline text: `\heading`, `\caption`, `\emph`, `\strong`, `\strike`, `\underline`, `\color`, `\format`, `\link`, `\nobreak`;
- visual children and stories: `\page`, `\spread`, `\group`, `\artwork` (a story there is local to it);
- one visual or one block, and an optional `\caption` above or below it: `\figure`;
- rows, and an optional `\caption` before or after them: `\table`; cells separated by `|`: `\row`;
- path segments: `\path`; shapes: `\union`, `\intersect`, `\subtract`; literal text: `\verb`, `\verbatim`; Lua: `\command`, `\lua`.

A command of text named here (one of blocks, inline text, rows or cells, a figure, `\list`, `\equation` or literal text) that is written without its body is incomplete, its opening brace missing, and stands as its bytes.

Visual objects and tables may also appear in text, where they are anchored: a visual is `inline` unless its `anchor` says otherwise, and figures and tables default to `above`. A `\frame` appears only among visual children. A built-in command where its parent's body does not admit it is an error at the command (3321), which names where it belongs: "`\frame` belongs on a page, not in `\paginate`".

**Paragraphs.** A blank line ends a paragraph, and so do the four blocks below; where a source line breaks never matters. A block written among a paragraph's lines sits inside it, and the paragraph continues after it with no first-line indent and no space before; a block between paragraphs stands alone. `\equation`, `\list`, `\quote`, `\verbatim`, `\figure`, `\table` and an inserted `\page` or `\spread` may sit inside a paragraph. `\heading`, `\block`, `\contents` and `\endnotes` never do: each ends the paragraph before it and starts a new one after it, wherever it is written, so text before one on its line ends the previous paragraph and text after one starts the next. For PDF tags a block inside a paragraph is a sibling block, and the text after it is a paragraph marked as continuing the one before. An inline command's body ends before a blank line: one not closed by then is incomplete.

**Breaks and sides.** A paginate starts on a new page. A break the current position already satisfies does nothing: `break-before: page` at the top of a page adds no page, and `break-before: right` on a paginate's first heading opens the paginate on a right page. Without a binding, pages have no sides: `left` and `right` decorations and breaks are errors, though spreads still place pages side by side. A side break may insert one blank page, which carries no decorations. `space-before` is dropped at the top of a column, frame or page, except after an explicit page break, so chapter openers keep it.

**Coordinates and angles.** The origin is the top-left of the parent and y runs downwards. A page's origin is its trimmed top-left corner; bleed and slug lie outside it. In a spread, bleed exists only on the spread's outer edges, so `area: bleed` on one of its pages stops at the spine. A spread's origin is its top-left. A shape's own coordinates have their origin at its `x` and `y`; `\line(to:)`, `\move` and `\to` points are in them, and a path's first outline starts at its origin. In a group, `fit` scales and places the children into the group's box; `clip`, `mask` and `wrap` geometry are in the group's coordinates after fitting; then the group's transform applies to all of it, so a clip turns with its group. A gradient spans its object's bounding box. Decoration artworks are in page coordinates. Angles follow InDesign: 0° points right and positive angles turn counter-clockwise, for rotation, skew and gradients alike. Shadow offsets are in page space. `matrix` uses the y-down convention of PDF and SVG.

**Anchored objects.** An object at `top`, `bottom` or `above` that does not fit in the column where its anchor falls forces a column break before its anchor line, leaving that column short; one taller than every column runs over its column's foot, an error. A short frame anchored `outside` or `inside` sits in that margin, one `gutter` of the text area (4 mm by default) away from it, its top at the anchor line. `outside` and `inside` objects take no room in the column and move no text.

**Wrap.** A wrap affects text on every page its outline overlaps (spread children reach both pages): frames and paginate text areas, whatever the paint order, except frames inside the wrapping object itself; `wrap-ignore: true` on a frame opts out. Decorations' wraps apply to their pages. An object anchored in text off its line takes a wrap, though not `wrap: outline` (3158); one in its line (3308) and a figure or table (3351) take none. Wraps add up: text avoids every outline that has one. `wrap: bounds` is the object's visible box after clipping; `wrap: outline` is its shape or the union of its children's ([Text wrap](#text-wrap) lists its limits). An auto-size frame whose size depends on a wrap that depends on it is an error.

**Names.** A bare name is the word of the option it stands in when that option takes it, else a declared name; a declaration is refused only where an option reading names of its kind takes the same word, and the namespaces are declarations, element ids and qualified names (`house.name`, `name.field`), each with what may collide, as [Names](#names) in §3 lists them. Declarations may come in any order; cycles are errors. Identical `\use` declarations (same id and file) are one; `\document` is allowed only in the main file.

**Inputs.** An `inputs:` entry is a value (the default; its type is the input's type, and a whole number written without a fraction is an `integer`, any other number a `number`), a type name (the input is required) or `\choice([a, b, …])` (one of those values, all different and of one kind; the first is the default). A plain list is a list-valued default. Type names are a closed set: `length`, `percentage`, `angle`, `number`, `integer`, `string`, `boolean`, `symbol`, `color`, `paint`, `geometry`, `list`; rich text goes in the one `\body`, short text in a `string` input. An artwork's inputs may not use the options of a use: `x`, `y`, `anchor`, `layer`, `style`, `alt`, `rotation` and the wrap options are reserved.

Inside an artwork an input's name stands for a value of its type wherever such a value is read, as a `\let` name does: `\group(rotation: turn, opacity: see)`, `width: size * 2`, `clip: cut`, a stroke's `cap: ends`, an option of a use inside it, and a `string` input's name written in a frame's text. Each use draws the artwork with the values it gives, read where the use is written (the calling document's names, or the inputs of the artwork the use stands in), and the defaults for the rest; uses giving equal values draw one instance, and a use giving every default draws the artwork as declared. A value of another kind than its input's, or a word its `\choice` lacks, is an error at the use (problem 3049). Where the artwork cannot use a value (a negative width, a word the option does not take), the error is the one that value written there would be, located at the value the use gave, or at the name when it reads the default. A required input reads, in the artwork as declared (a mask by name, the artwork's own extent), 1pt, 0deg, 100%, 1, an empty string, `[]`, black or `false`; a required `geometry` has none and is an error at the input, and so is `symbol`, as a word alone is no default: an artwork lists its words in a `\choice`. An element's own id is never an input. A command's inputs are Lua locals: a Lua keyword, `body`, `doc`, or a unit constant (`mm`, `pt`, `cm`, `pc`, `em`, `inch`) is an error (3420), and a command has at most 128 inputs (3420).

**Counters.** §8 [Numbering, logical order and the outline](#numbering-logical-order-and-the-outline) states the counter options and a format's placeholders. A page format may put text only before the number. Tables number themselves; each figure kind has its own counter.

**Maths.** Inside `\( … \)` and `\equation` the notation is Litryn's closed maths notation (§8 "Maths"): letters and digits, operators and relations, `^` and `_` (one character or a `{…}` group), `\frac`, `\sqrt`, `\binom`, sums, products and integrals with limits, Greek letters, `\text{…}`, `\operatorname{…}`, `\mathrm`, `\mathbf`, the accents `\hat`, `\bar`, `\vec`, `\dot` and `\tilde`, `\left` and `\right` delimiters, and the `pmatrix` and `bmatrix` environments written `\begin{…}` … `\end{…}`, inside maths only. Litryn commands do not apply inside. In an `\equation`, `\\` breaks lines and `&` aligns them; the equation has one number, at the right and vertically centred, which its lines share. The face comes from `math-font`.

**Scripts in prose.** `^` and `_` act only before a `{…}` group: `H_{2}O`, `m^{2}`, `1^{st}`. Anywhere else they are ordinary characters, so file names, web addresses and snake_case words stay as written. They use the font's OpenType superior and inferior glyphs, synthesized when it has none. Bookmarks, running heads and search use the plain characters.

**Verbatim.** `\verbatim` drops the line break after `{` and the line `}` stands on, where only spaces and tabs come before it, and removes the indentation its lines share, so it can be indented in the source; tabs align to `tab-size`.

**Fonts.** `\font("House Serif", file: "…", font-weight: 400, italic: false)` declares one face; its `font-weight` (100–900), `italic` and `font-width` match text's options of those names exactly. A variable font declared once without `font-weight` covers its weight range; `\font(…, font-width: 75%)` declares a condensed face or width range. Bold and italic are never synthesized: a missing face is an error, with no fallback to another family. Superscripts, subscripts and small capitals use the face's OpenType features and are synthesized when it lacks them. `language` controls hyphenation and locale shaping only; hyphenation exceptions are listed by language on `\document`. A placed PDF must embed its fonts, and SVG text must use declared fonts.

**Defaults and conflicts.** Where no default means anything, the option is required: `\story(through:)`, `\line(to:)`, a drawn rectangle's or ellipse's `width` and `height`, `default-layer` with `layers`. `fill` defaults to `none`; `stroke` to the default line, 1pt black, on a `\line` and on a drawn shape with no fill, to a line along a table's top and bottom and below its header rows, and to `none` on a shape with a fill, a frame and every other box. `x` and `y` are 0 wherever they are admitted (a frame, an image, a shape, a line, a path, an artwork's use and a group), and either may be negative, off the page or into its bleed: an object that states neither stands at its parent's origin. Every line width defaults to 1pt. Conflicts are derived from the reference: an option documented "instead of X" excludes X; one documented "with X" needs X (`content-align` with `fit` or `arrange`, `wrap-side` with `wrap`, `path-…` with `along`). A conflict is an error at the call.

**Errors and warnings.** An error is a problem with the source: syntax, an unknown name or option, a property no command has, a style setting an identifying or element-only option, a style that applies nothing on an element naming it, a wrong type, a conflict, a `\heading`, `\block`, `\contents` or `\endnotes` inside a paragraph, a value that cannot be used as a command written as one, table rows with different cell counts, a break to a side or a decoration by side without a binding, a missing file or font, a Lua failure or a result of the wrong kind, overset or unplaced text, and references that do not settle. Each error has a stand-in ([problems and their stand-ins](#problems-and-their-stand-ins), which names those not built yet, whose problem still refuses the publication): the document composes with the stand-in in its place, and the editor shows every page, marked where the problem stands. A document with an error is never valid: export asks before writing it, and compiling refuses it unless its problems are allowed. Warnings never block: a low-resolution image, an empty frame, an unused style, an object wholly off its page, a shape whose fill and stroke are both none, a style property no use of the style applies, a frame grown beyond the bleed, lines set beyond their tolerance, text that hyphenates in a language with no patterns.

**Page references.** `\ref(…, show: page)`, `\page-number` in flowing text and the page numbers of `\contents` are laid out with their final values: composition repeats until they stop changing. If they have not settled after four passes, it is an error at the first unsettled one.

**Reading order.** Text is read in page order: a paginate at its position; a root story at its first frame's position in page order (frames on one page in source order); a frame with its own text, and a story local to a page, at its page. Artwork and decoration text, and non-printing layers, are not in it. `\document(reading-order: [...])` moves the listed owners to the front, in that order; the rest keep their page order after them. Numbering and PDF tags use this one order.

**Non-printing layers.** Content on a layer named in `non-printing` lays out normally, wraps included, but is not painted in output, not tagged, and cannot be a reference target.

**The release and the document's identity.** The Litryn release (its bundled fonts, hyphenation patterns, shaping and line-breaking data) is chosen in the editor or project settings and passed to `litryn compile --release 2026.1`, as a LaTeX user chooses a compiler; it is never written in the document. The source and the chosen release decide the output, with one date where the source writes `\today` and no `date:` fixes it (`litryn compile --date 2026-12-14`): the same release and date give the same pages on every machine. The document's identity (its title, author, description and keywords) is part of its output, written into its PDF.

### Problems and their stand-ins

Every error has a defined stand-in, what the document holds in its place, so a document with
errors still composes: the rest of it is set as it would be without them, and each problem is
marked where it stands. A stand-in depends only on the source and the files it reads, never runs
anything, and is the same in `litryn compile`, the native editor and the browser editor. Each
problem code's stand-in is its class in the problem catalogue (`protocol/problems.txt`), which
`tools/validate.py modules` checks names one for every error code.

| Class | The problem | What stands in its place |
| --- | --- | --- |
| `closed` | an incomplete group: a closing brace, bracket, parenthesis, `]]` or `\)` is missing | the group closes at its recovery point, and the problem is marked there. An inline body (`\emph`, `\strong`, `\strike`, `\underline`, `\color`, `\format`, `\link`, `\nobreak`, `\heading`, `\caption`, a prose script) recovers at the end of its paragraph, so an unclosed `\strong{` changes that paragraph only; any other body recovers at its enclosing closer, or at the end of the source |
| `text` | a construct in text that cannot be set: syntax that fits nowhere, braces that open no command's body, an unknown command, a command without a part it needs, a call of the wrong kind for its place, a heading or block inside a formatting command, a misplaced part, maths that does not read, a Lua call that fails, or that is not run since one of its command before it met a [limit](#limits) (the one problem); bytes that are not text, which are those no UTF-8 holds and control characters but tabs, line endings and U+0085 | its exact source bytes, set as read-only text in the style of the text around it, in a problem mark: inline where it stands, or as paragraphs of its own when it stands on its own lines. A space or line ending between two words there is the text's, a blank line ends a paragraph where one may end, and runs of spaces show as written. It stands in alone, the innermost command the problem is in: the body, item, row, cell, caption or figure holding it is set as written, and a cell in error keeps the columns and rows it says it spans. An incomplete inline body stands in this way too, its bytes up to its recovery point. Each maximal run of bytes that are not text (3380) is one U+FFFD in a problem mark, one caret stop that Backspace and Delete remove whole, its bytes kept exactly until then; in a value (a String) the run is that value's error, its option left out, the problem at the run; one that an escape (`\u{1}`) or Lua writes stands so where it is set, the problem at the call that makes it, or for a list's marker at the item |
| `option` | an option or a value in error: an unknown option, a value of the wrong kind or out of range (a length without its unit among them), a conflict, an option given twice (the later one), an unknown name in a value | the option is left out, its default in force (or what the cascade gives), and the option is marked; an item in error in a list (a frame no `through:` can run through) is left out of its list; an object or declaration it leaves without what it needs (a rectangle's height) is left out with it, the one problem |
| `declaration` | a declaration in error: a style, shared value, font, library, artwork, command, story or include that cannot be read; anything at the root but a declaration | the declaration is left out: its name is unknown to its users, and each use is a problem of its own with its own stand-in; root text, Content or a call is left out |
| `object` | a page-tree object, shape or group that cannot be drawn as written | it is not drawn, and the box it gives (or a point at its `x` and `y`) is marked on its page; a shape an option takes (`clip: \path{…}`) goes with that option |
| `file` | a file that is missing, differs from its pin, is damaged or is of a form that cannot be read: an image, font, library or colour profile; and text in a family, a face or a character no font here has (`missing font`) | what names the file is left out, as an object in error is: an image on a page with what holds it, a library's `\use` or a profile's option whole (a library that only has problems of its own stands without what is wrong in it); in text the call naming it stands as its bytes, and a figure whose picture it is stands with its figure. A declared face stays declared and sets nothing: its text is set in its family's other faces, the nearest, else as if its list did not name the family, which is no problem of its own. Each image or face naming the file is the problem, listed once where the file is named. A host first supplies each missing file it can find (`litryn compile` reads it from the project; the editor holds what Open and Dependencies gave it), and only what it cannot supply stands in. Text no font here has is set in what [Selection](#selection) gives |
| `layout` | text or an object that cannot be set as written: a split, span, drop cap, wrap or keep that does not fit, an object that cannot stand at its anchor, text no column has room for | the paragraph or object is set without what cannot be set (a split or spanning paragraph as a plain one, text a wrap cannot be set beside as if no wrap reached it, its wraps' objects drawn all the same, an object at its anchor line); text no column has room for runs over its column's foot, or stands without the keep that asks for more |
| `reference` | a reference with no target, into non-printing content, asking for the number or title of a target that has none, reading the number of a page that has none, or that does not settle | the reference shows its written target (or the last pass's value), and `?` for a number its target lacks, in a problem mark |
| `export` | what one output form cannot take (the PDF/X-4 checks) | nothing in the document: it refuses that export only |
| `document` | the source cannot be read, a file opened in a book that does not include it, or the engine itself failing at a phase | refuses the whole document: these are the exceptions, each for its reason: there is no source, no place in the book or no composition to stand anything in |

A problem mark is a visible underline or box in the problem colour, a red the problem catalogue
names once (its `colour` line). Marks are the editor's presentation alone, never composed or
written. In the editor a mark maps to its exact source range: clicking it or Show in Source
selects that range. A problem's text is not editable on the page: its owner is the problem,
repaired in Source or by a quick fix the mark or the Problems list offers, each one Undo step:
remove an unknown command and keep its text, take a close current name, remove an option, number a
reference's target or every one of its kind, show its title or page instead. A name that names
nothing (a command, an option its command takes, a word of its value, a style, a shared value, a
paint, a layer, an id, a maths name) offers the closest current name in scope as a quick fix, and
`litryn compile` suggests the same one ("did you mean `\strong`?"); a removed spelling is never
suggested, being in no scope. Text beside a mark edits as any other. A mark whose range touches the
caret is drawn once typing rests (the editor's one rest signal) or the caret leaves it; its stand-in
composes at once. Export (PDF, SVG, PDF/X-4) of a document with problems asks once: "This document
has N problems.", listing each with **Show in Source**, then **Show problems** (the default) or
**Export anyway**, which writes the document as it composes, each problem standing in, with no mark.
`litryn compile` refuses it, naming the problems (exit 3); with `--allow-problems` it writes it, in
any format, the problems reported as warnings (exit 0). A stand-in never makes a document valid:
writing a library or a portable project keeps its own refusals, and the editor always shows how many
problems there are.

The stand-ins are for problems in text, a header's, a footer's and an included file's among it: syntax, an unknown command, and a
problem lowering or evaluation finds at a command in text, which stands in as its bytes whatever
its class (an option or value in error there marks the whole call, listed with that option's or
value's problem, and a call whose Lua fails or draws what cannot be drawn standing so at every place
that calls it), in a body a command forwards too, a figure's picture or caption, an item, a row
and a cell among them; text where a body takes none (a word between two items) makes the call that
holds it the problem; and for the option, declaration and object problems the publication's
declarations, styles, page tree and values find, each left out as if not written: an option at its
binding (a value of the wrong kind, a length without its unit or with none a value has, arithmetic
with no result, written or read through a name, a call to no command or not in its command's form),
an object it leaves without what it needs with it, a declaration or root text whole, an object with
what it holds, text in a page tree's body alone
(3010, the page and its objects kept), a declaration's problem in a page tree's body with its
object (what syntax finds missing or in error between options or a record's fields, as while it is
typed, is not written either, and what that leaves in error is syntax's one problem); and for an
image file that is there but does not read (damaged, cut short, of a form not read, an SVG whose
text no declared face sets), each image naming it left out, or standing as its bytes in text, and
for a file that is no CMYK profile, the option naming it left out; and for a paragraph that cannot
take its lanes (3082, 3083) or its span (3085, 3086), set without them, which composition decides
as it sets the paragraph, so only that paragraph changes; and for text beside a wrap holding what a
wrap cannot be set beside (3122, 3161 to 3164), or a wrap meeting the
lines an object at a column's top or bottom moves (3160), set as if no wrap reached it, the problem
at the first paragraph that could not take it (for 3160 the object); and for a column's footnotes a
wrap reaches into (3159), standing as if it did not, the text above them going around it, the
problem at the first of them; and for an object at a column's top or bottom in text that
cannot take one (3096), standing at its anchor line, the problem at the object, and one written in a
footnote (3305) or a table's cell (3419), standing at its anchor line, the problem at its
`anchor`; and for a list nested past eight levels (2002), standing as its bytes; and for text a
shaped or path frame cannot take (3122), set as without the shape or off the path; and for a
`first-baseline` in text a wrap reaches (3166), as if not written, and a frame fitted to its text
that a wrap reaches (3176), the wrap moving none of its text, both at the option; and for
margins, paper, columns or a gutter that leave a paginate's text no room (3701), the first of its
`gutter`, `columns`, `margin`, `size`, `height` and `width`, then of `\document`'s, without which
there is room; and for a
footnote's paragraph with a break or a span (3090) or a table (3418), set as a plain paragraph of
the note, the problem at that paragraph; and for a turned cell holding what turned text cannot (3155), set upright, the problem at
its text; and for a frame whose lines `vertical-align` cannot move (3165), its lines at its top, the
problem at the option, marked as the box its text has; and for a part of a table whose header and
footer rows leave its row no room in any column from there on (3089), set without them, the problem
at the table's first such row, marked as that row's first cell's lines; and for a table wider than
its column less its indents (3441), its columns set narrower in proportion, the problem at its first
text; and for text no column from
there on has room for as it is written (3091), set at a column's top past the column's foot or
without the keep that asks for more, the problem at its paragraph, marked as its lines; and for a story set in frames on printing and
on non-printing layers (3065), read as its first frame's, listed at the first frame that differs;
and for a margin note that would leave its page (3107), left out
and marked where it would stand, and one written last in its text or its table cell standing beside
its own line; and for an object with a wrap written last there (3352), taking its own line and
standing in it as with no wrap, its wrap moving no text, the problem at the object; for a reference
to a missing target (2001), which stands as `?`; and for a file that is missing, differs from its
pin or, for a face, is no usable font (3002, 3003, 3028, 3250), its image left out (marked at its
box, or its point, as any left-out object), its call in text standing as its bytes, a `\use` left
out whole, and a face's text set in its family's other faces, else in the next family of its
`font-family` list, else in the default one; and for text whose face or characters the document has
not (3421), set in what stands in for them ([Selection](#selection)), a face marked at the first
text asking for it, the characters wherever they are set. A left-out object of a page's tree is
marked on that page: the box its `x`, `y`, `width` and `height` give where each is written as an
exact length (a name it reads is not), else the point its `x` and `y` give, an unread one 0, in what
holds it; one in an artwork, a decoration or a paginate's decorations is listed only. A paragraph
set without lanes or a span is marked by the box of its lines in the frame its first line is set in.
Every refusal names its problem's code at the bytes it judges; a syntax problem lowering reaches
keeps syntax's code at its own bytes. Among them: styles whose `base:` chain circles (3400, the
closing `base:` left out), an artwork reaching itself (3401), an outline built from itself (3402)
and a `\document` after the first (3317), each declaration left out; an id naming no outline (3404, the option left out), story
(3405) or frame (3406, left out of its list); a frame a story's list names again (3407, the later
listing left out); one library or path used under two names (3409, the later `\use` left out); a story
listed twice in `reading-order:` (3410, the option left out); a name that must be one plain word
(3411); a call lacking an option its form needs (3412, left out); a record value
lacking a field its option needs, as a tab stop without `at` (3416, that option, or that item of
a list, left out); `body:` written as a declaration's
option (3413); a `sha256:` pin that is not 64 lowercase hexadecimal digits (3414); `matrix:`
beside the named transforms (3415, the map left out); an option or `\document` field written twice (3300); and an id
two elements share (3271), a label two headings, figures, equations or tables share among them: a
page's, frame's, story's or paginate's is left out of the later one, which keeps its text and
pages, and references to the id reach the first.
A value of a style or of `\document` that only evaluation checks (`font-weight`, `color`,
`hyphenate`, `align`: 3035), reached through a text owner's `text-style:`, a `base:` chain, a
`for:` style, a `\block` or the document's style, is left out with its option, the problem at the
value and listed once however many texts read it; a dotted name there naming no library or shared
value is left out with its property (3029).
Whatever else layout fails at stands in too. The commands written in that paragraph stand as their
bytes; where it still fails, all its text does, each run of it as one U+FFFD; and where that fails,
the command in text around it as its bytes, and so on outwards. The problem is the one layout names,
at the place it names, which then stands in before the rest of its paragraph, or else 3443 at what
stands in, which takes no caret: it is mended in Source. Only a failure with nothing left to stand
in for, or no memory, refuses the document.
A problem whose stand-in would leave the rest unbuildable still refuses the publication (at the
first problem), as does a face whose declared weight or width its variable axis lacks (3251),
a use of an artwork whose copies' places do not settle (3273, a guard no known document
reaches: a copy's text never changes its use's size, and a wrap in it settles) and every reference
problem not named below; a footnote with
`numbering: none` is the exception, numbered as by default (problem 2008). The quick fixes are built
for a name that names nothing where it stands, an option its command (built-in or declared) does not
take, a reference to an unnumbered target, one asking for a title its target lacks and a format with
nothing in its braces; marks on a reference's stand-in are not.

### Limits

Every count or depth the language bounds, with its reason. A limit of meaning stays; one that is
only an implementation bound is marked *bound* and is lifted when what it guards no longer needs
it (STATUS). Each is refused where written, with the problem named.

| Limit | Value | Reason |
| --- | --- | --- |
| `hyphenate-limit` | any whole number, 0 for no limit | none: a count longer than any run bars nothing more |
| `keep-with-next` | any whole number, 0 for none | none: a count longer than the next paragraph keeps all of it |
| `orphans`, `widows` | 0 to 8 lines | *bound*: the paragraph search's keep record |
| `hyphenate-min-word`; `hyphenate-min-before`, `hyphenate-min-after` | 1 to 32; 1 to 16 letters (3261) | the patterns' own word rules |
| `drop-cap`; `drop-cap-letters` | 1 to 10 lines; 1 to 8 letters (3079) | a drop cap is a paragraph's opening |
| `split`; `span` | 2 or more lanes; 2 or more columns (3081, 3084) | none: an unsigned 32-bit count, each lane and column wide enough for its text |
| A frame's or paginate's `columns` | 1 or more | none: an unsigned 32-bit count, each column wide enough for its text |
| `font-weight` of text; of a `\font` | 1 to 1000; 100 to 900 (3024, 3252) | OpenType's weight axis; a face's weight class |
| A table's columns; a cell's `span` and `row-span` | 1 or more | none: an unsigned 32-bit count, each column wide enough for its text |
| List nesting | eight levels (2002) | *bound*: the marker and indent records |
| Heading levels | 1 to 6 (3044, 3171) | the outline's six levels |
| Group nesting | 15 groups, what they hold the 16th level (3011) | *bound*: the page tree's group stack |
| Maths nesting | 48 (3202) | *bound*: the maths layout's recursion |
| The size of a part of maths that cannot break (an `\equation` whole) | 335 times its text's size, in a face of 1,000 units to the em as the release's is; 163 in one of 2,048 (3203) | *bound*: a glyph's place in its part, a 32-bit record shared with all text. Inline maths of any number of parts has no bound |
| A boolean shape (`\union`, …) | 16 operands, depth 8 | *bound*: the outline clipper |
| Syntax nesting | 64 levels of brackets and bodies (a call in an argument takes about four) | *bound*: the parser's recursion |
| Calls in arguments | none of their own: as deep as the syntax lets them (fourteen) | memory: a value's evaluation is held within the graph's depth quota, 128 |
| `\command`s, and the length of each | any number, any length | none: each is read where it stands |
| A command's inputs | at most 128 (3420) | Lua's: each input is a Lua local, of which a function holds 200, leaving the code room for its own |
| A `value:` | 127 operations one inside another, as a sum of 128 terms holds them (3420) | memory: its evaluation is held within the graph's depth quota, 128 |
| One call of a Lua command | 100,000 bytes of Lua, 100,000 steps, 4 MiB of memory, 10,000 calculations and pieces of Content, 100,000 bytes of text (3435) | a loop that never ends must stop its command, not the document. The calls of a document have none between them |
| `\include` | 16 below the main file (3156); files, any number | *bound*: the book walk's chain of open files |
| A gradient | 2 or more colours (3061) | none: each distinct list of stops held once, which every paint naming it shares |
| A line's `dash` | 1 or more lengths | none: each distinct list held once, which every line naming it shares |
| A `\choice`'s values; a list value's items | 1 or more; any number | none: each held in the graph's growing lists |
| Wraps reaching one column | any number | none: a column reads every wrap that reaches it, and a line's room is cut by each |
| A drawn outline | 4096 segments within ±4096in (3017) | *bound*: the outline clipper's exact grid |
| A counter's `start`; a page producer's | 1 to 4294967295 | a counter's width: a count numbers nothing past it, and none starts at 0, which a record holds as no start |
| `stylistic-sets` | 1 to 20 | OpenType's `ss01` to `ss20` |
| Page-reference settlement | four passes (3077) | a reference that moves its own target may never settle: four passes report it, located |
| Fitting hanging punctuation by page side | four compositions (warning 4069) | the first paragraph still changing sides, with the last breaks kept |
| Settling texts whose objects reach each other | four compositions (warning 4061) | an object that reaches another text can move an object there to where it reaches a third: the fourth composition is kept, with a warning at the first wrap still found |
| Prose scripts (`^{…}`, `_{…}`) | 24 levels, a deeper one at the 24th's size | each level is 7/12 of the size holding it: the 24th of 12pt text is less than a millionth of an inch |
| A length; a number | 4096in, or 4096em, either way; 19 digits (3033) | layout's 64-bit units, in which every sum of a page's lengths has room |
| A placed SVG | its elements, nesting and scopes, coordinates within a million units (3118) | *bound*: the SVG reader's budgets |
| A marker | 1 to 15 bytes (3172) | a list marker is a short sign |
| A spot ink's name | 1 to 127 bytes of UTF-8 | PDF's limit for a name: the ink's separation is written as one |
| A caption's `label-separator` | 0 to 15 bytes (3603) | the text between a label and its text is a short sign, as a marker |
| Stretchable spaces in one piece of inline maths | 255; any after stay rigid | *bound*: a maths glyph's record of the spaces before it. Only maths kept whole by `\nobreak` holds so many, since a piece ends at each operator it may break after |
| Figure kinds | none | each kind counts apart |
| Document layers | any number | none: a name is found among them sorted, and a page visits only the layers its content paints on |
| Text values: `\let` strings, titles, tab leaders, ids, names, numbering formats, page labels, language tags, project file paths, font family names | any length | none: each is held whole wherever it is read |
