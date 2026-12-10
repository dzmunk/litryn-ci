# Litryn language — iteration 12

Status: chosen design for review. Not current engine syntax and not an implementation.
This document is self-contained: it replaces iteration 11 entirely.

Scope: the workflow of InDesign and Affinity Publisher (pages, frames, threaded stories,
parent items, layers, styles); from LaTeX, the writing features (meaning-based markup,
maths, automatic numbering, cross-references, footnotes) and the readable command syntax.

## 1. Principles

Every rule below follows from one of these. A proposal that breaks one needs an explicit,
recorded reason.

| | Principle | What it rules out |
| --- | --- | --- |
| P1 | **One owner per operation.** Each capability is written in exactly one place. Documented short forms are the one exception, and each is exactly one longer form: `\strike`, `\underline`, `\color` (one text property each) and `\frame(…){text}` (a story through one frame). | The same effect available on several commands. |
| P2 | **Compose fundamentals.** If a few fundamental commands combine into an effect, no command gets an option for it. | Option lists that grow per object kind. |
| P3 | **Flat by default.** Independent settings are plain options (`width`, `columns`, `gutter`, `wrap-gap`). Records only for values whose parts mean nothing alone (a colour, a point: `origin`) and for edges, corners, lines and ranges (`margin: (inside: 20mm)`, `stroke: (paint: rust, width: 0.5pt)`, `stroke: (top: ink)`, `word-spacing: (max: 150%)`, `shadow: (blur: 3mm)`), which merge by name. Families share a first word: `wrap-…`, `column-…`, `hyphenate-…`, `path-…`. | Nested records to set one independent thing; families named inconsistently; one kind of value spelled several ways. |
| P4 | **Writing reads like writing.** Semantic commands are short and LaTeX-like; prose never needs a property bag; common source stays short. | HTML-like tag and attribute soup. |
| P5 | **A name means one thing everywhere**, with one type. | `layout` as both a command and an option; `none` meaning "off" in one place and "jump" in another. |
| P6 | **Reuse whole things by name.** Styles, values, artworks and commands are declared with a name and used whole. A use varies only through what the thing offers: inputs, a style's `base`, options. | Overrides of a reused thing's parts; hidden linked state. |
| P7 | **Omission is the documented default.** Where no default means anything, the option is required. | `auto` spellings, empty parentheses, arbitrary sizes. |
| P8 | **Refer to a thing by writing it.** A call can stand as a value: `clip: \ellipse(…)`, `for: \heading(level: 2)`. | Parallel record spellings such as `(kind: ellipse)`; role strings such as `heading-2`. |
| P9 | **Separate operations are separate commands.** An option is a setting of one operation, never a switch between operations; neither is the layout of the source. | `op: intersect`, `block: true`, a command whose meaning depends on standing alone on its lines, `data: "M0 0 L…"`. |
| P10 | **Source and release decide the pages.** The language holds exactly what decides what appears on the pages. The Litryn release (its bundled fonts, hyphenation patterns, shaping and line-breaking data) is chosen in the editor or project settings, or `litryn compile --release 2026.1`, as a LaTeX user chooses a compiler; it is never written in the document. The GUI copies and performs one-time actions that write ordinary source; workspace state never changes the pages. How pages are written out (PDF standard, compression, marks, page range) is a tool setting, not language. The same source and release give the same pages on every machine. The document's identity (title, author, description, keywords) is part of its output. | Hidden template, preset or layer state; date- or machine-dependent output; release or export settings in the document. |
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

- Options are named, unordered and optional; a duplicate is an error. Options attach only
  directly after the name; at most one body (or literal group) follows directly after the
  name or the options. Anything after it is text.
- A command's **subject** comes first, without its name:
  - a command that **declares a name**: that name. `\style(body, …)`, `\artwork(header)`,
    `\command(measured, …)`, `\font("House Serif", …)` (the family), `\use(house, …)`, and
    every element with an id: `\story(feature, …)`, `\frame(col-1, …)`,
    `\paginate(chapter-one, …)`, `\page(cover)`, `\figure(wall){…}`,
    `\heading(method, level: 2){…}`, `\equation(mean){…}`, `\table(tides, …)`;
  - a **use or reference**: its target. `\ref(wall)`, `\link(method)` or
    `\link("https://…")`, `\contents(\heading, …)`, `\ref(\heading(level: 1), show: title)`;
  - a command that **inserts or applies one value**: that value. `\color(rust)`,
    `\image("wall.jpg")`, `\tint(rust, amount: 40%)`, `\space(thin)`,
    `\include("chapters/one.litryn")`, `\format(smallcaps)`, `\block(callout)`,
    `\linear-gradient([harbour-blue, sand], angle: 90deg)`, `\choice([left, right])`.

  Everything else is named: `\style(for: \heading(level: 2), …)`, `\list(kind: numbered)`.
  A `\let` has no subject: its options are the names it declares, `\let(ink: …, rust: …)`.
  A `\command` names its subject with `subject:`.
- **A declared name is used by writing it as a command**: an artwork `\tag(x: 5mm){Methods}`,
  a string `\edition`, an outline `\badge(x: 62mm, fill: sand)`, a command `\gutter(2)`. In
  option values names stay bare: `fill: rust`.
- Short forms: `\strike`, `\underline` and `\color` are `\format(strike: true)`,
  `\format(underline: true)` and `\format(color: …)`; `\frame(…){text}` is a story routed
  through that one frame.
- Values: lengths (`15mm`, `11pt`), percentages, angles (`8deg`), numbers, strings,
  booleans, symbols (`cover`), records `(top: 2mm, bottom: 4mm)`, lists `[a, b]`, and calls
  (`\ellipse(width: 20mm, height: 10mm)`). Arithmetic on quantities is exact; a binary `+`
  or `-` needs spaces (`a - 5mm`), a leading minus is a sign (`-5mm`). Units: `mm`, `cm`,
  `in`, `pt` (1/72 in), `pc` (pica, 12 pt), `em`, and `fr` in table column widths. The full
  value grammar is in §12.
- `[[ … ]]` (or `[=[ … ]=]` when the text contains `]]`) encloses any text exactly, as a body
  or an option value; in prose `[[` is ordinary text. It is the form for literal text that
  has unbalanced braces.
- Besides commands, text has only these notations: a blank line separates paragraphs;
  `\( … \)` encloses inline math; in prose `^` and `_` make a superscript or subscript of a
  following `{…}` group (`H_{2}O`, `m^{2}`, `1^{st}`) and are ordinary characters anywhere
  else, so `field_notes.txt` is safe; a `|` separates table cells inside `\row`. Escapes: `\\`,
  `\{`, `\}`, `\^`, `\_`, `\|` write those characters; `\-` is a discretionary hyphen;
  `\--` writes two hyphens; `\` before any other punctuation writes it. `$` is ordinary text.
- Comments, as in Lua: in code (the root, option lists, visual bodies, between list items
  and rows) `--` starts a comment anywhere on a line. In text, only a line beginning with
  `-- ` is a comment; any other `--`, as in `tool --help`, is text, and `\--` writes two
  hyphens at the start of a line. `--` and `---` are never turned into dashes: type – and —
  directly.
- The file root holds declarations and page producers only; prose belongs to a text owner.
- Exact token rules are in §12.

## 3. The vocabulary

Sixty-two commands in seven groups. Most documents use a dozen.

### Declarations

| Command | Options | Meaning |
| --- | --- | --- |
| `\document` | `size, width, height, margin, bleed, slug, binding, first-page, columns, gutter, column-rule, numbering, decorations, layers, default-layer, non-printing, style, reading-order, baseline-grid, baseline-grid-start, paper, cmyk-profile, hyphenate-exceptions, title, author, description, keywords` | Document defaults for every page producer, and the document's identity. Creates nothing. |
| `\let` | its options are the names: `\let(ink: (…), rust: (…), edition: "Third edition")` | Named values: lengths, colours, tints, gradients, lines, records, lists, strings or geometry. |
| `\style` | subject `id`, `for, base`, any properties | A reusable bundle of options: paragraph, character and object styles in one (§6). |
| `\font` | subject `family`, `file, weight, italic, width, sha256` | A font face, or every weight of a variable font. |
| `\use` | subject `id`, `file, sha256` | A `.litryn` library; its names are `id.name`. |
| `\artwork` | subject `id`, `inputs` | A reusable visual composition, with private stories; `\body` marks where a use's text goes. |
| `\body` | — | Inside an artwork's story or frame: the text of the use being drawn. |
| `\choice` | subject `values` (a list) | A choice in `inputs:`, the first value the default: `side: \choice([left, right])`. |
| `\command` | subject `id`, `inputs, subject, value, takes, returns`; Lua in braces | A native value function (`value:`), or a command implemented in Lua (§9a). |
| `\lua` | Lua in braces | Shared Lua helper functions for `\command` bodies. |

`inputs:` is one grammar on `\artwork` and `\command`: a value is a default (the input's type
is the default's type: `tone: sand`; a plain list is a list default, `dash: [3pt, 2pt]`), a
type name means required (`depth: length`), and `\choice([left, right])` is a choice whose
first value is the default. Type names are a closed, reserved set (§12).

**A declared name is used by writing it as a command.** An artwork is placed,
`\tag(x: 5mm){Methods}`; a `\let` string or number is shown as text, `\edition`; a `\let`
outline is drawn, `\badge(x: 62mm, fill: sand)`; a command is called, `\gutter(2)`. In option
values names stay bare: `fill: rust`, `decorations: [folio]`.

### Page producers and text owners

| Command | Options | Meaning |
| --- | --- | --- |
| `\paginate` | subject `id` (optional), `size, width, height, margin, bleed, columns, gutter, column-balance, column-rule, numbering, start, decorations, layer` | Auto-flowing text; generates as many pages as the text needs. |
| `\page` | subject `id` (optional), `size, width, height, margin, bleed, numbering, start, decorations` (`x, y` inside a free spread) | One designed page holding a visual tree. |
| `\spread` | `arrange` (`row`, `column`, `free`) | Two or more pages shown together, plus objects across them; any count, mixed sizes. |
| `\story` | subject `id`, `through` (required) | Finite text routed through named frames. |
| `\include` | subject `file` | Splices another file's producers, root stories and declarations in place (§7). |

### Visual objects (leaves)

| Command | Options | Meaning |
| --- | --- | --- |
| `\frame` | subject `id`, `x, y, width, height` or `area`; `shape` or `along`; `columns, gutter, column-balance, column-rule, inset, vertical-align, first-baseline, grow, wrap-ignore, fill, stroke, corner`, path options, wrap options, `style` (object style); optional text body | A region that receives text: a story's, or its own body's. |
| `\image` | subject `file`, `pdf-page, pdf-box, sha256, width` or `height, alt, x, y, anchor`, wrap options, `style` | Placed art (PNG, JPEG, TIFF, PDF, SVG, PSD, AI) at its natural size or scaled. |
| `\rectangle` | `x, y, width, height` (required) or `area`, `corner, fill, stroke, overprint, anchor`, wrap options, `style` | Draws a rectangle; as a value, its outline. |
| `\ellipse` | `x, y, width, height` (required) or `area`, `fill, stroke, overprint, anchor`, wrap options, `style` | Draws an ellipse; as a value, its outline. |
| `\line` | `x, y, to` (required), `stroke` (black; with arrowheads `start`, `end`), `overprint, style` | Draws a straight line. |
| `\path` | `x, y, fill, stroke, overprint, anchor`, wrap options, `style`; body of segments | Draws any outline; as a value, its outline. |
| a declared artwork, `\name` | `x, y, anchor, layer, style, alt`, wrap options, the artwork's inputs; body: text for `\body` | Places the whole artwork. |

### Composition (the one owner of visual operations)

| Command | Options | Meaning |
| --- | --- | --- |
| `\group` | `alt, x, y, width, height, area, anchor, arrange, columns, rows, gap, fit, content-align, rotation, scale, skew, origin, matrix, clip, mask, opacity, blend, shadow, glow, feather, layer`, wrap options, `style` | Arranges, fits, transforms, clips, masks and applies effects to its children. With no options it changes nothing. |

### Geometry and paint values

| Command | Meaning |
| --- | --- |
| `\union{…}`, `\intersect{…}`, `\subtract{…}` | Combine outlines; drawn with the options of `\path`, or used as a value. `\subtract` removes later children from the first. |
| `\move`, `\to`, `\close` | Path segments, only inside `\path`; `\to(x:, y:, via:)` is straight, or curved through `via`. |
| `\linear-gradient`, `\radial-gradient` | Gradient fills as values, the list of stops as the subject: `\linear-gradient([harbour-blue, sand], angle: 90deg)`, evenly spaced, or `(at: 30%, color: sand)` records for exact positions. |
| `\tint(color, amount)` | A tint of a colour, as a value: `fill: \tint(rust, amount: 40%)`. |

### Writing

| Command | Meaning |
| --- | --- |
| `\heading(id, level, contents, start, style)` | A heading; level defaults to 1. |
| `\emph`, `\strong` | Emphasis and importance (semantic). |
| `\strike`, `\underline`, `\color(value)` | Short forms of one text property each. |
| `\format(style, …properties)` | Applies a style (its subject) and character properties to text within a paragraph; always inline. |
| `\block(style, …properties){…}` | Applies a style (its subject) and paragraph properties to whole paragraphs, and is the paragraph box of callouts and sidebars. |
| `\quote{…}` | A block quotation. |
| `\list(kind, start, style)` + `\item` | Lists, `kind: bulleted` (default) or `numbered`; `kind` and `level` (the nesting depth) are identifying for `for:`. |
| `\link(to)`, `\ref(to, show, which, from)` | Links and generated cross-references; any element with an id is a target, and a heading kind, `\ref(\heading(level: 1))`, is the current one on the page (running heads). |
| `\verb{…}`, `\verbatim{…}` | Text shown exactly as written, inline and as a block. The body is literal: nothing inside is markup, braces only nest. |
| `\equation(id, style){…}` | Displayed mathematics; inline math is `\( … \)`. |
| `\figure(id, kind, anchor, span, align, style)` + `\caption` | A visual or block anchored in its text, with a caption above or below; each `kind` has its own counter. |
| `\table(id, …)` + `\row` + `\cell` | Tables, numbered by themselves and captioned with `\caption` (§8). |
| `\contents(of, depth, page-numbers, entry-style, style)` | A generated table of contents, or a list of figures or tables. |
| `\space(kind)`, `\newline`, `\tab`, `\nobreak{…}` | Explicit spaces (`thin, hair, em, en, figure`), a forced line break, a tab character, text kept on one line (also the non-breaking space). |
| `\footnote{…}`, `\endnote{…}`, `\endnotes` | Notes at the bottom of the column, or collected where `\endnotes` stands. |

### Fields (generated text)

`\page-number` and `\page-count` (usually in decorations). The current heading is
`\ref(\heading(level: 1), show: title)`, and a `\let` string is shown by writing its name,
`\edition`.

## 4. The two models and how they meet

**Flow (`\paginate`).** You write text; pages appear as the text needs them. You describe
the pages, never place them: `size`, `margin`, `bleed`, `columns`, `decorations`,
`numbering`. The text area of every generated page is the margin box, divided into
`columns`. Generated pages hold nothing authored except decorations. This is InDesign's
primary text frame with smart text reflow, used for books, reports and articles;
decorations are its parent-page items.

**Design (`\page`, `\frame`, `\story`).** You design each page; a story's text runs
through the frames listed in its `through:` route. Frames can be any shape, in any number,
on any page: InDesign and Affinity threaded frames. Text that fits one frame (a caption, a
folio, a headline) is written in the frame itself: `\frame(x: …, y: …){…}`.

**Rules where they meet:**

1. **The document is a sequence of page producers.** At the root, `\page`, `\spread`,
   `\paginate` and `\include` appear in reading order and produce pages in that order.
   `\document(first-page: right)` (default; `left` for a magazine that opens on a spread)
   sets the side of page 1 when there is a binding.
2. **A paginate starts on a new page.** `break-before: right` (or `left`) on its first heading
   or paragraph opens it on that side; a side needs a binding and may insert one blank page.
   A break the current position already satisfies does nothing.
3. **A page written inside a paginate is inserted after the page on which its position in
   the text falls.** That page fills normally; the inserted page follows; the text continues
   on the next generated page. **A spread inside a paginate** follows once a left page is
   next: text keeps filling generated pages until then. **At the root**, a spread starts on a
   left page; if the previous page is a left page, one blank page is inserted (a warning).
   Inserted pages inherit the paginate's settings and are designed with the full visual
   model, including their own text (a caption, a pull quote).
4. **Each frame has exactly one text owner**: a `\story`, or its own body. A paginate never
   fills authored frames, and a story never continues onto generated pages. The two never
   share text.
5. **To change page settings partway, start another paginate.** Headings, numbering and
   references continue across producers in reading order. Within one paginate,
   `break-before: right` on a heading style opens chapters on right pages.
6. **Settings inherit downward:** `\document` → `\paginate` / `\page` → inserted pages;
   pages in a spread inherit from the document or the paginate that holds the spread.
   Nearest wins per option; records such as `margin` and `decorations` merge by key.
   `binding` and `first-page` are set only on `\document`.
7. **Sides and blank pages.** Without a binding, pages have no sides: side decorations and
   side breaks are errors; spreads still place pages side by side. Blank pages inserted by a
   side break or a spread carry no decorations.

What the GUI provides on top (never in the language, P10): master pages (applying one copies
its frames and objects into pages; its shared art becomes decorations), smart reflow of
designed pages (adding pages and extending `through:` when a story overflows), page setup
dialogs, presets, starter files and pasteboard spacing.

## 5. Visual composition

Leaves place and paint: `x`, `y` (or `area`), size and paint. **Everything else is
`\group`'s job**, in one fixed order:

1. arrange the children (`arrange`, `gap`) or keep their positions;
2. fit the arrangement into the group's box (`width`, `height`, `fit`, `content-align`);
3. clip (`clip`), then mask (`mask`);
4. the group's own transform (`x`, `y`, `rotation`, `scale`, `skew`, `origin`, or `matrix`);
5. effects (shadow, glow, `feather`), then `opacity`, then `blend`.

Effects come after the transform: shadow offsets are in page space, as in InDesign.

- **Arrange**: `row`, `column` or `grid` with `columns: 3` (or `rows: 2`; giving both is an
  error); `gap` is the space between children. In a row or column, children's cross-axis
  alignment is `content-align`. Omitted, children keep their own positions.
- **Content-align** (for fitting and arranging): one of nine positions, `top-left` … `center`
  … `bottom-right`. It is distinct from the paragraph property `align`.
- **Fit**: `contain`, `cover` or `stretch`; omitted, nothing is scaled. Fitting never clips
  and never recomposes text.
- **Clip** takes geometry: `bounds` (the group's box), `outline` (its children's combined
  shape), a geometry call, or a `\let` name. Cropping in the GUI edits exactly this.
- **Mask** takes an artwork name or an inline `\group{…}`; its alpha controls visibility.
- **Transform**: `rotation` is an angle; `scale` a percentage and `skew` an angle, or an
  `(x:, y:)` record when they differ;
  `matrix: [a, b, c, d, e, f]` in the y-down convention of PDF and SVG, instead of the
  others.
- **Effects** are records that merge by part, or just a paint: `shadow: (paint: black,
  offset: (x: 1mm, y: 1mm), blur: 1mm, opacity: 75%)` (those are its defaults), `glow:
  (paint: white, blur: 2mm, opacity: 75%)`, `shadow: black`; `feather` is a length.
- **Layers**: `layer: images` names the layer a page's top-level child belongs to (§7).
- **Area**: `area: page | bleed | margins` on a leaf that has both a width and a height
  (rectangles, ellipses, frames) or on a group sizes and places it to that box of its page:
  `\rectangle(area: bleed, fill: dusk)`. Images and instances have no `area`: they are
  fitted to a box with a group. In a spread, bleed exists only on the spread's outer edges,
  so `area: bleed` stops at the spine.

Geometry values: `\rectangle`, `\ellipse`, `\path`, `\union`, `\intersect` and `\subtract`
written where a value is expected describe an outline; paint options there are an error.
`\let(lens: \intersect{…})` names one; `\lens(x: 5mm, fill: sand)` draws it, and joins a
boolean body the same way. The fill rule is non-zero; holes are
made with `\subtract`.

Paint: `fill` is a colour, a tint, a gradient call, or `none`. **Every line is one kind of
value**: `stroke`, `column-rule`, `row-rule`, `underline`, `strike`, `overline` and
`text-stroke` take a paint, or a line record of `paint`, `width` (1pt), `dash: [3pt, 2pt]`,
`cap`, `join`, `align: inside | center | outside`, `start` and `end` (arrowheads, on lines
and paths) and `offset` (text lines); each option lists the parts it accepts. A line record
merges by part, so `stroke: (width: 0.5pt)` on a `\line` is thin and black; lines are named
like colours, `\let(hairline: (paint: ink, width: 0.25pt))`. `fill` and `stroke` default to
`none` (a `\line`'s stroke to black); a drawn shape with no paint is a warning.
`overprint: none | fill | stroke | both`. `alt` belongs to the picture (`\image`,
`\group`), not to `\figure`. **Every box uses these names**: frames, shapes, tables, rows,
cells and the paragraph box all take `fill`, `stroke`, `corner` and `inset`, and on a box
`stroke` may be an edge record, `(top: ink, bottom: hairline)`, each edge a line. Text lines
take a line or `true` for the text's colour: `underline: rust`.

Colours: RGB `(r:, g:, b:)` in sRGB; CMYK `(c:, m:, y:, k:)` in the document's
`cmyk-profile` (an ICC file; default device CMYK); grey `(gray: 40%)`; Lab `(l:, a:, b:)`;
spot `(spot: "Name", fallback: (c:, m:, y:, k:))`, normally named with `\let`. Built-in:
`black` (K100; text in the built-in `black`, and only that, overprints its fill by default,
as InDesign's [Black]), `white`, `paper` (the
document's `paper:` colour, default white, painted only where used as a paint) and
`registration`. A tint of a spot stays that ink.

Text wrap (on any placed leaf, a use of an artwork, or a `\group`), InDesign's wrap types:
`wrap: none | bounds | outline | <geometry> | jump | jump-column` (`jump`: no text beside
it; `jump-column`: the text continues in the next column), `wrap-gap` (an Insets value) and
`wrap-side: both | left | right | largest | towards-spine | away-from-spine` (sides only). Who receives a wrap, and what `bounds`
and `outline` mean after clipping, is in §12.

Placed art: `\image` keeps vector art vector; `pdf-page:` picks a PDF page, `pdf-box: crop |
art | trim | bleed | media` its box (default `crop`). Its natural size comes from the file (pixels at their stored
ppi, 72 ppi if none; a PDF's crop box). One of `width` or `height` scales it
proportionally; both is an error (fit it in a `\group` instead). `wrap: outline` on an image
follows its alpha channel or vector outline. A placed PDF must embed its fonts, and SVG text
must use declared fonts.

Frames: rectangle by `x, y, width, height`, or `area: margins | page | bleed`; any shape by
`shape: <geometry>` (text flows inside it); text on a path by `along: <geometry>`.
- A frame has its own `fill`, `stroke` and `corner`, and its own text settings:
  `columns`, `gutter`, `column-balance`; `column-rule` (a line); `inset` is Insets; `vertical-align: top | center |
  bottom | justify`; `first-baseline: ascent | cap-height | x-height | leading | <length>`
  (default `ascent`); `wrap-ignore: true` lets wrap pass through. A frame's `style:` is its
  object style and never passes text properties to its text (§6); text that needs another
  starting style is wrapped in a `\block`.
- **Text in one frame**: `\frame(x: …, y: …){text}` is a story of its own routed through
  that frame, with no `\story` and no id needed. A frame with a body cannot be in a
  `through:` route.
- **Auto-size**: on a rectangular frame (no `shape`, `along` or `area`) that is the last
  frame of its route, or holds its own text, an omitted `height` fits the text and an
  omitted `width` too fits the longest line. `grow: down` (default) keeps `y` as the top
  edge; with `grow: up`, `y` is the bottom edge. An auto-size frame never oversets; growing
  beyond the bleed is a warning.
- **Text on a path** (`along:`) threads like any frame. The area options (`columns`,
  `gutter`, `inset`, `vertical-align`, `first-baseline`, `grow`) are errors with it. Path
  options: `path-side: top | bottom`, `path-align: baseline | center | ascender |
  descender`, `path-effect: rainbow | skew | ribbon | stair | gravity`, `path-start`,
  `path-end`.

**Anchored objects.** An `\image`, `\group`, use of an artwork, shape, `\table` or `\figure`
written inside text is anchored there and moves with the text. A visual is `inline` unless its
`anchor` says otherwise; figures and tables default to `above`. `anchor:`

| `anchor:` | Where it sits |
| --- | --- |
| `inline` | In the line, like a large character. The default for a visual. |
| `above` | On its own line. The default for `\figure` and `\table`. |
| `top`, `bottom` | At the top or bottom of the column where the anchor falls. |
| `outside`, `inside` | In the page margin beside the anchor's line (margin notes, side figures); `outside` follows the binding. |

`x`/`y` nudge an anchored object from that position; wrap options apply as usual. `span`
(`all` or a number of columns) and `align: start | center | end` place figures, tables and
other anchored objects across and within the column. An object at `top`, `bottom` or
`above` that does not fit in the column where its anchor falls forces a column break before
its anchor line, leaving that column short; one taller than a column is overset (an error).
A short frame anchored `outside` or `inside` is a margin note: it sits in that margin, one
`gutter` of the text area (default 4mm) from it, its top at the anchor line. `outside` and
`inside` objects affect text only through wrap.

## 6. Styles

A style is a reusable bundle of option values: paragraph, character and object styles are
one mechanism. Its subject names it; `for:` makes it the default for matching elements;
`base` builds on another.

```
\style(body, font-size: 11pt, leading: 15pt)
\style(for: \heading, font-family: "House Serif", keep-with-next: 2)
\style(for: \heading(level: 2), font-size: 16pt, font-weight: 700)
\style(for: \caption, font-size: 9pt)
\style(for: \frame, inset: 2mm)
\style(boxed, stroke: (paint: black, width: 0.25pt))
\style(callout, fill: sand, inset: 3mm, stroke: (paint: rust, width: 0.5pt))
\style(pull-quote, stroke: (top: rust, bottom: rust), inset: (top: 2mm, bottom: 2mm))
\style(photo, shadow: (offset: (x: 1mm, y: 1mm), blur: 2mm, opacity: 40%))
```

- **Applying.** `style:` on an element; `\block(name){…}` for whole paragraphs;
  `\format(name){…}` for text within a paragraph; `for:` for every matching element. Every
  visual and text element takes `style:`; page producers and stories take none.
- **Option classes.** Every option is one of three classes, marked in the reference:
  - *property*: styles may set it and the cascade resolves it (typography, paint, effects,
    counter formats, wrap, frame and table settings);
  - *identifying*: written on the element and used to select it in `for:`:
    `\heading(level)`, `\list(kind, level)`, `\figure(kind)`;
  - *element-only*: identity, structure, placement and content: `id`, `x`, `y`, `width`,
    `height`, `area`, `through`, `anchor`, `alt`, `layer`, `file`, `start`, `header-rows`,
    `column-widths`, ….

  A style setting an identifying or element-only option is an error. A property no command
  has is an error; one the element lacks is a warning. Page producers take no `for:`
  styles: page settings are options only. `base:` chains; a cycle is an error.
- **Matching.** `for:` takes a call with only identifying options; every other command
  matches by name alone (`for: \frame`, `for: \caption`, `for: \footnote`, Lua commands).
  **Specificity** is the number of identifying options in the call:
  `for: \list(kind: numbered, level: 2)` beats `for: \list(level: 2)`, which beats
  `for: \list`. Two matching styles of equal specificity are an error only when both set the
  same property on the same element. Included files count as the document; between
  libraries, the later `\use` wins; the document beats every library.
- **Resolution**, per property, the first that applies:
  1. the element's own options;
  2. its `style:` (for `\format` and `\block`, their subject);
  3. matching `for:` styles, the most specific first;
  4. for text properties only: the value inherited from the enclosing text element, then
     the document style, the root of text inheritance;
  5. the default.

  A style applied by `\format(name)` or `\block(name)` reaches nested elements (a
  `\heading`, an `\emph`) only through step 4, so their own `for:` styles still win. Visual
  properties stop after step 3 and use their defaults: they never inherit, and neither does
  the paragraph box.
- **Frames.** A frame's `style:` is its object style: it uses only the frame's own options
  (`inset`, `columns`, `gutter`, `vertical-align`, `first-baseline`, `fill`, stroke options,
  `corner`, column rules). A frame never passes text properties to its text, so text never
  changes when it moves to another frame. Text owners take no text style: a story, a
  paginate or a frame's text that needs another starting style is wrapped in
  `\block(name){…}`.
- **Relative values** (`em`, percentages of the font size) inherit as written and resolve
  against the element's own font size: `leading: 1.4em` inherited by a 24pt heading is
  33.6pt. In `font-size` itself they resolve against the parent's size. `em` outside text is
  an error.
- `italic: toggle` turns italic on, or off inside italic text; `\emph`'s default style uses
  it.

Typography in InDesign terms, all flat properties:

- **Paragraph**: `align` (`start | end | center | justify | start-justify | center-justify
  | full-justify`), indents, `space-before` (dropped at the top of a column, frame or page,
  except after an explicit page break), `space-after`, `direction: ltr | rtl`; the
  paragraph box, with the names every box uses: `fill`, `stroke` (a line, or edges, so
  paragraph rules and borders are its edges: `stroke: (top: rust)`), `corner`, `inset`, and
  `box-width: column | text | <length>` (a `\block` with a box draws one box around it, and
  adjacent paragraphs with the same box share one, so a callout or sidebar in flowing text
  is a style); `drop-cap: <lines>`, `drop-cap-letters`, `drop-cap-style`;
  `first-line-style`; `tab-stops: [40mm, (at: end, align: end, leader: ". ")]` and
  `tab-size` (a length); `span: all | <n>` and `split: <n>` with `split-gutter`;
  `baseline-grid-align`.
- **Keeps and breaks**: `keep-with-next: <lines>` (0 off), `keep-together`, `widows`,
  `orphans`; `break-before: column | frame | page | left | right` (a side break may insert
  one blank page).
- **Hyphenation**: `hyphenate` (default on), `hyphenate-min-word`, `hyphenate-before`,
  `hyphenate-after`, `hyphenate-limit`, `hyphenate-capitalized`, `hyphenate-zone`; the
  exceptions are listed by language on the document:
  `\document(hyphenate-exceptions: (en-gb: ["tide-way", "harbour-master"]))`.
- **Character**: `font-family`, `font-size`, `font-weight`, `font-width`, `italic`, `color`
  (any paint), `tracking` (fixed letter spacing), `baseline-shift`, `horizontal-scale`,
  `vertical-scale`, `slant`, `text-stroke` (a line); text lines `underline`, `strike` and
  `overline`, each a line of `paint`, `width` and `offset`, or `true` for the text's colour;
  `overprint`; `language` (hyphenation and locale shaping only); `math-font`.
- **OpenType**: `caps: normal | small | all-small | all`, `figures: default | lining |
  oldstyle`, `figure-spacing: default | proportional | tabular`, `ligatures`,
  `discretionary-ligatures`, `kerning: metrics | optical | none`, `fractions`, `ordinals`,
  `swash`, `stylistic-sets: [1, 3]`, `features: ["ss01"]` for any other tag.
- **Font fallback**: bold and italic are never synthesized; a face the family lacks is an
  error. Superscripts, subscripts and small capitals use the face's OpenType features and
  are synthesized when it lacks them, as InDesign does.
- **Justification**: `composer: paragraph | line`; three range records that merge by name,
  `word-spacing: (min: 80%, desired: 100%, max: 133%)`, `letter-spacing` (0% throughout,
  which is off; `(min: -2%, max: 2%)` turns it on) and `glyph-scaling` (100% throughout,
  off). Writing one part never changes another. `protrusion` hangs punctuation into the margin (InDesign's
  optical margin alignment).
- **Lists**: an item's marker hangs in the item's indent, `marker-gap` (default 0.5em)
  from its text; bulleted items take `marker: "•"`.

## 7. Pages, spreads, decorations, layers, output

- **Size**: `size: a4 | a5 | letter | …`, or `width:` and `height:` directly. Every page may
  differ. `bleed` and `slug` are insets beyond the trim; the slug is page content area
  beyond the bleed.
- **Binding**: `\document(binding: none | left | right, first-page: right | left)`. With
  binding, `margin` may use `inside` and `outside`, and pages have sides. An insets record
  mixing `left`/`right` with `inside`/`outside` is an error; a nearer edge replaces the edge
  it maps to on that page.
- **Spreads**: `\spread{\page{…} \page{…}}` with any number of pages (gatefolds included),
  `arrange: row` by default, `column`, or `free` with `x`/`y` on each page. Visual children in
  the spread body besides its pages are in spread coordinates (a photograph across the
  spine). A spread paints layer by layer: for each declared layer, the pages' content of
  that layer in page order, then the spread's own children of that layer. Without layers,
  spread children paint above the pages. Bleed exists only on the spread's outer edges.
- **Decorations**: whole artworks painted on pages, InDesign's parent-page items.
  `decorations: [folio]` is every page; by page, `(first: […], left: […], right: […],
  rest: […])`. For each page the most specific key that is set wins: `first` >
  `left`/`right` > `rest` > the plain list. `first` is the first page of a paginate and
  every page opened by a `break-before` page break; `left` and `right` need a binding;
  `rest` is every other page. Designed `\page`s use `left`, `right` and `rest`. A nearer
  record merges with the inherited one by key, like insets; `[]` clears a key. An entry may
  be a use with inputs: `[\header(tone: rust){Results}]`.
- **Varying reused artwork** (instead of master-page overrides): set an input; give a page a
  shorter decorations list; use a field (`\ref(\heading(level: 1), show: title)`,
  `\page-number`) for page-dependent text; or detach a copy in the editor. There is no override syntax.
- **Layers**: `\document(layers: [background, images, text, notes], default-layer: text)`
  declares their order, bottom first; with `layers`, `default-layer` is required. Any
  top-level child of a page may take `layer:` (usually a group); a page's children follow
  the declared order (out of order is an error), and content without `layer:` counts as the
  default layer at its source position. `layer:` on a nested object is an error. Paginate
  text and short frames belong to the default layer; `\paginate(layer:)` changes it for one
  paginate. A decoration's children are top-level children of the page, painted before the
  page's own content, each in its layer: an artwork that paints on a layer holds a top-level
  `\group(layer: furniture){…}`; its other children are in the default layer. The GUI's Layers panel edits these groups across pages; showing and
  locking are workspace state. `\document(non-printing: [notes])` names layers whose
  content is not part of the output (InDesign's "Print layer" off): it lays out normally,
  wraps included, but is not painted in output, not tagged and cannot be a reference
  target.
- **Page numbering** uses the counter options of §8: `numbering: arabic | roman |
  upper-roman | alpha | upper-alpha | symbols | none`, or a format with text only before the
  number (`"A-{n}"`, `"{n:i}"`, exactly a PDF page label), and `start: 1` to start the count
  again. Words such
  as "Page 3 of 12" belong in the decoration. Every page counts, printed or not.
- **Includes** (InDesign books): `\include("chapters/one.litryn")` at the root splices that
  file's page producers, root stories and declarations in place. Declarations share one
  namespace with the main file and its libraries; a duplicate is an error, except identical
  `\use` declarations (same id and file), which are one. `\document` is allowed only in the
  main file. Each file keeps
  its own source identity and history. Numbering, references and reading order continue
  across files.
- **Identity**: `\document(title:, author:, description:, keywords: […])` is part of the
  output, written into its PDF. PDF bookmarks always come from headings and tags from
  structure and `alt`, in reading order.
- **Export presets are not language.** PDF standard (PDF/X-4, PDF/A), compression, image
  downsampling, printer's marks, whether bleed or slug is included, page range, output
  format and bookmark depth are editor or project settings, `litryn compile` flags, or a
  preset file beside the document, never inside it. They change how the pages are written
  out, never what is on them.
- **The release** is chosen in the editor or project settings, or with
  `litryn compile --release 2026.1`, never in the document (P10). It fixes the bundled
  default font, maths font, hyphenation patterns and shaping and line-breaking data.
- **Trust and output**: output (export, compile) of a document whose Lua is not trusted is
  refused; the editor shows a preview with "needs trust" blocks but never exports it.

## 8. Writing details

- Paragraphs are separated by blank lines, and only by blank lines; a single line break is a
  space. A block among a paragraph's lines sits inside it (§12).
- Style roles are calls: a style `for: \heading(level: 2)` styles every level-2 heading.
- **Inline and paragraph scope.** `\format(name, …){…}` applies a style and character
  properties to text within a paragraph and is always inline. `\block(name, …){…}` applies a
  style and paragraph properties to whole paragraphs; its subject is the style.
- **References**: any element with an id is a target: `\heading(method){Method}`,
  `\ref(method)`. `\ref` shows the target's formatted label ("Figure 2.1"); `show: number`
  only the number, `show: title`, `show: page` (also for frames: "continued on page 34").
  With a heading kind as its target, `\ref(\heading(level: 1), show: title)` is the current
  heading of that kind on the page, for running heads: `which: first | last` picks the first
  or last on the page, else the last one before it; on designed pages, `from:` names the text
  owner whose headings are read, by default the last heading before the page in reading
  order.
- **Counters**: every numbered thing (pages, headings, figures, tables, equations,
  footnotes, numbered lists) takes the same options:
  - `numbering`: a style, `arabic | roman | upper-roman | alpha | upper-alpha | symbols |
    none` (`symbols`: *, †, ‡, §, ‖, ¶, then doubled; `none` turns the counter off), which
    gives the kind's default label; or a format string, the label itself, with placeholders:
    `{n}` this counter (arabic, or `{n:i}`, `{n:I}`, `{n:a}`, `{n:A}`, `{n:*}`), `{1}`…`{6}`
    the current heading numbers of those levels in their own styles, `{p}` the parent list
    item's label, `{tab}` a tab: `"Chapter {n}"`, `"Appendix {n:A}"`, `"{1}.{n}"`,
    `"Figure {1}.{n}"`, `"{p}{n}."`;
  - `number-style`: a character style for the label;
  - `reset-at: \heading(level: k) | page | none`: where the counter restarts by itself;
  - `start: <n>`: element-only, written on the element and never in a style: the counter
    restarts here at `n` (`\heading(start: 1, style: appendix){Tide tables}`).

  Headings and equations default to `numbering: none`; figures, tables, footnotes and pages
  to `arabic`. A heading's counter restarts at any heading of a lower level, and a format
  containing `{k}` restarts at level-k headings unless `reset-at` says otherwise. Default
  labels:

  | Element | Label |
  | --- | --- |
  | `\heading` | `"{n}"` at level 1, `"{1}.{n}"` at level 2, `"{1}.{2}.{n}"` at level 3, … |
  | `\figure` | `"Figure {n}"`; any other kind its name capitalised, `"Plate {n}"` |
  | `\figure(kind: listing)` | `"Listing {n}"` |
  | `\table` | `"Table {n}"` |
  | `\equation` | `"({n})"` |
  | `\footnote`, `\endnote` | `"{n}"` |
  | `\list(kind: numbered)` | `"{n}."` |
  | pages | `"{n}"` |
- **Lists**: `\list(kind: numbered){…}`; `kind` (default `bulleted`) is identifying, and so
  is `level`, the nesting depth, set by nesting.
- **Figures** are anchored in their text (default `anchor: above`) and move with it; there
  are no floats. A figure's body is one visual or one block (`\verbatim`, a short frame) and
  an optional `\caption`, above or below as written. `kind:` (default `figure`) is
  identifying, and each kind has its own counter: `\figure(kind: listing)`, `kind: plate`.
  `span` and `align` place it across and within the column (§5).
- **Contents**: `\contents(\heading, depth: 3, page-numbers: true, entry-style: [toc-1,
  toc-2])`; the entry styles are by level, the last repeating; `\style(for: \contents, …)`
  sets the document's default. `\contents(\figure(kind: plate))` lists plates and
  `\contents(\table)` tables. A tab stop with a leader in an entry style puts the page
  numbers at the right. `\heading(contents: false)` leaves a heading out.
- **Notes**: `\footnote{…}` at the reference point; notes sit at the bottom of the column in
  which their reference falls and may split across columns. The notes of one column form a
  footnote area, which is one box: the `for: \footnote` style's `stroke: (top: hairline)`
  with `box-width: 30mm` draws the separator once above it, and its `space-before` is the gap
  above it. The same style sets the notes' text, their counter (`reset-at: page`,
  `numbering: symbols`) and `mark-style:` for the reference mark. `\endnote{…}` collects at
  `\endnotes`.
- **Fields**: `\page-number`, `\page-count` (the last page's number, label style included);
  the current heading through `\ref`; a `\let` string or number written as `\edition`.
  `\page-number` may stand in any text; in flowing text it settles like `\ref(show: page)`
  (§12). No date or file-name fields (P10).
- **Spaces, tabs and hyphens**: `\space(thin)` (`thin | hair | em | en | figure`); Unicode
  space characters typed directly are kept. Ordinary spaces next to `\space`, `\tab` and
  `\newline` merge into them. `\-` is a discretionary hyphen: a break whether or not the
  paragraph hyphenates, shown as a hyphen only where a line ends there; a word holding one breaks
  only there (task amendment 14). `\nobreak{…}` keeps its text on
  one line, which is also how a non-breaking space is written: `\nobreak{10 mm}`. `\tab` is a
  tab character, aligned by the paragraph's `tab-stops`: positions, or records
  `(at: end, align: end, leader: ". ")` (default every `tab-size`).
- **Equations**: one number per equation, at the right and vertically centred; lines broken
  with `\\` share it.
- **Tables**:

  ```
  \let(hairline: (paint: ink, width: 0.5pt))
  \style(table-head, font-weight: 700, stroke: (top: ink, bottom: hairline))

  \table(tides, column-widths: [16mm, 1fr, 1fr], header-rows: 1, header-style: table-head){
    \row{Time | Height | Note}
    \row{06:12 | 2.4 m | High water}
    \row(stroke: (bottom: ink)){\cell(span: 2){Calm all morning} | 0.3 m}
    \caption{Readings at the outer wall.}
  }
  ```

  `\table` is a block in text; it can be anchored. Its body is `\row`s and an optional
  `\caption` before or after them, which takes the table's own label (`"Table {n}"`). A
  row's body is its cells separated by `|`; a cell that is exactly one `\cell(…){…}` takes
  options. The number of columns comes from the rows, spans counted; rows with different
  counts are an error. Cells hold blocks. Tables, rows and cells are boxes, with `fill`,
  `stroke` (whole or by edge) and `corner`.
  - Table: `column-widths` (lengths, percentages of the table width, or `fr` shares of the
    rest; default `1fr` each), `width` (default the column width), `header-rows`,
    `footer-rows` (both repeat after every break), `cell-inset`, `fill`, `stroke` (the outer
    border), `corner`, `alternate-fill` (every other body row), `row-rule` and `column-rule`
    (inner rules, lines), `header-style`, `span`, `align`, `anchor`, `style`.
  - Row: `fill`, `stroke` (its edges, drawn across the table), `min-height`, `style`.
    Booktabs is a header style with `stroke: (top: ink, bottom: hairline)` and
    `stroke: (bottom: ink)` on the last row.
  - Cell: `span`, `row-span`, `fill`, `stroke` (whole or by edge), `corner`, `inset`,
    `vertical-align`, `rotation: 0deg | 90deg | 180deg | 270deg`, `style`.

  Rows never split; a table breaks between rows across columns, frames and pages.

## 9a. Scripting

Lua is the scripting language. A command implemented in Lua is declared with `\command`:
its signature is Litryn, read without running anything; its braces hold Lua.

```
\command(measured, inputs: (depth: string), subject: depth, takes: inline){
  doc.strong{ doc.forward(body), doc.text(" (" .. depth .. ")") }
}
\command(column-width, inputs: (count: 2), returns: length){ (180 - (count - 1) * 5) / count * mm }

\paginate{
  The tide reached \measured("2.4 m"){the outer wall} at six.
}
```

- **Signature.** `inputs:` uses the shared grammar (§3); `value:` instead of a Lua body makes a native value function (below). `subject:` names the input written
  first without its name. `takes: inline | blocks | none` (default `none`) says what body
  the command takes; the Lua code sees it as `body`. `returns:` says what it produces:
  `inline` (default), `blocks`, `visual`, or a value type (`length`, `color`, `string`, …),
  which lets the command be used in option values. Completion, defaults, hover help and
  option errors work before trust, and the result's kind decides statically where a call may
  stand. A result of another kind is an error at the call.
- **The braces hold Lua**, the engine's Lua 5.1, read with Lua's own rules (strings, comments
  and tables need no escaping). Inputs are local variables (hyphens become underscores:
  `font-size` is `font_size`) and the call's body is `body`. So an input may not be named like a
  Lua keyword, `body`, `doc` or a unit constant, two inputs may not agree once hyphens read as
  underscores, and a command has at most 128 inputs; each is an error at the declaration. Code that is one Lua expression
  returns it, as the Lua prompt does; otherwise it uses `return`. Units are constants: `mm`,
  `pt`, `cm`, `pc`, `em`, `inch`; `3 * mm` is an exact length, and a plain Lua number
  combined with a length is first converted to the nearest decimal with nine fractional
  digits (§12).
- **Results.** `doc` has one constructor per built-in command, with options by name,
  hyphens as underscores, and `body` for the body: `doc.heading{level = 2, body = "Method"}`;
  plus `doc.text` (plain text), `doc.forward` (the author's own text, which stays editable),
  `doc.show` (a value formatted as text) and `doc.fr(n)`, a table column's `fr` share
  (`column_widths = {16 * mm, doc.fr(1), doc.fr(2)}`; task amendment 15). A returned Lua
  string is plain text, never markup.
- **Native value functions need no Lua**: `\command(gutter, inputs: (n: 1), subject: n,
  value: n * 4.5mm)` is called as `\gutter(2)` and needs no trust: its `value:` is an
  expression of the inputs, computed by Litryn. Use Lua only for logic: loops, strings, data.
- **Where scripts live.** `\command` declarations in the document or in a `.litryn` library
  (called as `\tide.round`); a root `\lua{…}` holds shared helper functions only. There are
  no `.lua` libraries.
- **Trust.** A document containing Lua parses and renders before it is trusted; each call
  shows as a block marked as needing trust, with its source, and an object depending on a
  Lua value shows as "needs trust". The editor asks once whether to trust the document.
  Trust is bound to a hash of all Lua bytes the document reaches, its own and its
  libraries'; any change asks again. Opening a document never runs its code by itself, and
  an untrusted document cannot be exported.
- **Determinism.** Scripts have no file, network or clock access and a fixed random seed.
  Lengths and percentages reach Lua as exact quantity objects, and numbers as Lua numbers; `pairs` iterates in sorted key
  order; the maths and number-formatting functions are pinned. Limits are counted in Lua
  instructions and memory, never time, and each call runs in a fresh environment, so the
  same inputs always give the same output and a result can be reused until they change.
- **Editing.** Generated output is a block in the editor: selecting it shows its source.
  Author text a script passes through with `doc.forward` stays directly editable.
- **Errors** (an unknown command, a wrong option, a script failure, a wrong result kind) are
  diagnostics at the call. Built-in command names are reserved, and so are `choice` (of inputs) and
  `index`, `cite`, `bibliography` and `glossary`, set aside for planned commands; a command
  cannot define them.

## 9. Language versus GUI

| In the language (live, whole, reproducible) | In the GUI (copies and one-time actions that write source) |
| --- | --- |
| Styles, values, artworks, decorations, layers order | Master pages, presets, starter files |
| Page settings of a paginate | Page setup dialog, smart reflow of designed pages |
| `arrange`, `fit` relationships | Align once, distribute once, fit once |
| Clip and mask geometry | Crop tool, mask tool |
| Story routes (`through`) | Threading tool, add-pages-and-thread |
| Non-printing layers (`non-printing`) | Show/hide/lock layers, selection, zoom, pasteboard; export presets (PDF standard, marks, bleed, compression, page range) |
| Captured image bytes | Photo adjustments (they capture a new image) |
| The source | The Litryn release used to compile it (bundled fonts, hyphenation patterns, shaping data), chosen like a LaTeX compiler |

## 10. Parity check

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
| Auto-size frames | omitted `height`/`width`, `grow` |
| Baseline grid | `baseline-grid`, `baseline-grid-align` |
| Anchored objects (inline, above line, custom), margin notes, objects spanning columns | `anchor:`, `span`, `align` |
| Span and split columns | `span`, `split` |
| Text wrap: bounding box, contour, sides, jump object, jump column | `wrap`, `wrap-gap`, `wrap-side` |
| Graphic frames, crop, fit content | `\group(width, height, fit, clip)` |
| Placed PDF, AI, SVG, PSD; page and crop box | `\image(pdf-page:, pdf-box:)` |
| Pen tool paths, compound paths, pathfinder | `\path` segments, `\union`/`\intersect`/`\subtract` |
| Strokes and stroke styles: dashes, caps, joins, alignment, arrowheads | line values, `stroke: (paint:, width:, dash:, cap:, join:, align:, start:, end:)`, named with `\let` |
| Gradients, tints, overprint | `\linear-gradient`, `\radial-gradient`, `\tint`, `overprint` |
| Opacity, blend modes, drop shadow, glow, feather | `\group` options |
| Layers (order, print/non-print) | `layers`, layer groups, `non-printing` |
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
| Index, citations, conditional text, GREP and nested styles, data merge, live captions; separate fill/stroke/text opacity, inner shadow, bevel, directional feather, gradient midpoints, colourising greyscale images | **Later:** not expressible yet |

Beyond InDesign and Affinity, deliberately: maths (`\( … \)`, `\equation`), automatic
numbering formats, `\verb` and `\verbatim`.

## 11. Changes from iteration 11

Removed or replaced:

- `\rule` (→ `\style(for:)`); `\shape` and `\draw` (→ geometry calls named with `\let`);
  `\layout` page patterns (→ editor master pages, page settings, separate paginates); the
  `\decorations` marker command (→ decorations on layers).
- `\verbatim(block:)` and `\verbatim(language:)` (→ `\verb`, `\verbatim`, with no
  highlighting, which is not reproducible across releases); `\math` (→ `\( … \)` and
  `\equation`); `\figure(placement: float)` (→ anchored figures); the `texpt` unit.
- The paginate `through:` prefix; path `data` strings and `fill-rule` (→ segments and
  `\subtract`; the fill rule is non-zero); `\curve` (→ `\to(via:)`).
- `facing-pages`, `binding-edge` and `binding` on paginates (→ `\document(binding)`);
  `style` on pages, spreads, paginates, stories and frames' text (→ `\block`);
  `\spread(gap:)` (editor state) and `\spread(arrange: none)` (→ `free`).
- Records for independent settings (→ flat options): `size` (→ `width`, `height`),
  `columns` (→ `columns`, `gutter`), wrap (→ `wrap`, `wrap-gap`, `wrap-side`), `align`
  (→ `content-align`). Strokes, rules, borders and text lines (→ one line value, a paint or
  a record merging by part, and edge records on boxes); shadow and glow (→ effect records).
- `wrap-side: skip | column` (→ `wrap: jump | jump-column`); `balance`, `ignore-wrap`,
  `align-to-grid`, `hyphenation`, `hyphen-…` (→ `column-balance`, `wrap-ignore`,
  `baseline-grid-align`, `hyphenate`, `hyphenate-…`).
- `word-stretch`, `word-shrink`, `font-expansion` and boolean `tracking` (→ the range records
  `word-spacing`, `letter-spacing`, `glyph-scaling`); fixed `letter-spacing` (→ `tracking`).
- `\paginate(start:)` (→ `break-before: left | right`); page `restart` and
  `numbering-prefix`, `numbered`, `Roman`, `Alpha` (→ `start`, `numbering` with a style or a
  format string, `upper-roman`, `upper-alpha`); `\list(ordered:)` (→ `\list(kind:
  numbered)`).
- `path:` for files (→ `file`); `\image(page:, crop:)` (→ `pdf-page`, `pdf-box`).
- Gradient bodies and `\stop` (→ a list of stops as the subject, with `(at:, color:)`
  records); `\outline` (→ `\contents`); `\instance` (→ an artwork's name written as a
  command); running-head and value fields (→ `\ref(\heading(level: 1))` and a `\let` name
  written as a command); `\blankline`.
- The frame's 40 × 30 mm and the image's 40 mm defaults (→ auto-size and natural size);
  transforms and effects on leaves (→ `\group`); the frame's `bounds: margins` (→ `area`);
  spread `spine`; overrides of artwork parts; second bodies; export recipes (→ editor and
  `litryn compile` presets).

Added: the value grammar, option classes and records that merge by name; subjects written
first; a declared name used by writing it as a command; `\let` naming several values;
`inputs` (on `\artwork`, `\command`), `\choice` and `\body`; `\command` with native
`value:` functions or Lua bodies; `\block`; line values, edge records, named lines,
`box-width`; `\union`, `\intersect`, `\subtract`; `\move`, `\to`, `\close`; gradients with
stop lists and `\tint`; `\( … \)`, prose `^` and `_` before braces, `\verb`, `\verbatim`,
`\contents` of headings, figures and tables with `entry-style`, `\quote`, `\page-count`;
`\style(for:)` with specificity, and object styles; frames with their own text, frame fill,
stroke and corner, `shape`, `along` and path options, `vertical-align`, `first-baseline`,
auto-size and `grow`, column rules; `anchor` and `area`; arrowheads; CMYK, spot, grey and
Lab colours, built-in colours and `overprint`; placed PDF, SVG, PSD and AI; `blend`,
shadow, glow, `feather` and `skew` on `\group`; `layers`, `default-layer`, `non-printing`;
grid `arrange`; `first-page` and `slug`; spreads of any size with art across the spine;
paragraph boxes and rules as their edges, drop caps, tabs and tab stops, spans and splits,
the baseline grid, keep and break options, hyphenation settings and exceptions, OpenType and
character properties, `font-width`, justification ranges; decorations `first` and `rest`;
`\footnote`, `\endnote`, `\endnotes`; tables, captioned and numbered by themselves;
`\include`; counters with format strings, and figure kinds; the document's identity;
`\space(kind)`, `\-`, `\nobreak`; the release chosen like a compiler; a deterministic Lua
sandbox.

## 12. Rules

**Values.**
- Strings are `"…"` with the escapes `\"`, `\\`, `\n`, `\t` and `\u{…}` (a Unicode code point in hexadecimal); nothing else in a string is special.
- Numbers are digits with an optional fraction (`2.5`), with no exponent; a leading `-` is a sign. Quantities have their unit attached: lengths (`15mm`; `mm`, `cm`, `in`, `pt`, `pc`, `em`), percentages (`50%`), angles (`8deg`), and `fr` shares in table column widths.
- Quantities are exact rationals, as in the engine's quantity contract; rounding happens once, at layout.
- Operators: `*` and `/` bind before `+` and `-`; a binary `+` or `-` needs spaces around it; parentheses group. A length plus or minus a length is a length; a length times or divided by a number is a length; a length divided by a length is a number; a percentage times a length is a length; numbers combine as usual. Anything else is a type error.
- A parenthesised value with a `name:` at its top level is a record; otherwise it is grouping, `(a + b) * 2`. `()` is the empty record. Lists `[a, b]` allow a trailing comma. Symbols (`cover`), `true`, `false` and `none` are bare words, and a call `\name(…)` is a value where an option takes one. A call whose result is a quantity is also an operand of arithmetic, `\gutter(2) + 1mm`, and its arguments may name shared values or call further, nesting at most eight calls deep.
- A literal group `[[…]]` is recognised only as a body (directly after a command name or its options) or as an option value; in prose `[[` is ordinary text.
- In Lua, lengths and percentages are exact quantity objects. A plain Lua number combined with a quantity is first converted to the nearest decimal with nine fractional digits, a tie going to the even last digit, so `(180 - 10) / 3 * mm` gives the same length everywhere.

**Records and lines.** Records hold values whose parts mean nothing alone (colours, points) and edges, corners, lines and ranges. Every record merges by name with the one it overrides, so `shadow: (blur: 3mm)` in a style changes only the blur and `word-spacing: (max: 150%)` only the widest word space. A line is a paint, or a record of `paint`, `width`, `dash`, `cap`, `join`, `align`, `start`, `end` and `offset`; each line option lists the parts it accepts, and a bare paint is `(paint: …)`. On a box (a frame, shape, table, row, cell or the paragraph box), `stroke` may also be an edge record `(top:, bottom:, left:, right:)` whose edges are lines; paragraph rules are edges of the paragraph box.

**Option classes.** Every option is a *property* (styles may set it, and the cascade resolves it), *identifying* (it selects the element in `for:` and is written on the element: `\heading(level)`, `\list(kind, level)`, `\figure(kind)`) or *element-only* (identity, structure, placement and content: `id`, `x`, `y`, `width`, `height`, `area`, `through`, `anchor`, `alt`, `layer`, `file`, `start`, `header-rows`, …). The reference marks each option. A style that sets an identifying or element-only option is an error.

**Tokens.** A command name is letters, digits and hyphens, starting with a letter; a hyphen continues it only when a letter or digit follows. Dotted segments qualify a name (`house.body`, `\tide.round`) or read a record field (`card.width`). Options attach only directly after the name: in `\ref(wall) (above)` the second parenthesis is text. At most one body or literal group follows, directly after the name or the options; anything after it is text. Ordinary spaces next to `\tab`, `\newline` or `\space` merge into it; next to any other command they are kept. Any command may be followed by an empty body `{}`, which means nothing, to end it before text: `\page-number{}(draft)`. Escapes: `\\`, `\{`, `\}`, `\^`, `\_` and `\|` write those characters; `\(` starts inline maths and `\)` ends it; `\-` is a discretionary hyphen; `\--` writes two hyphens; a backslash before any other punctuation writes it.

**Names in use.** A declared name written as a command uses it. An artwork is placed: `\tag(x: 5mm){Methods}`, with a use's options (`x`, `y`, `anchor`, `layer`, `style`, `alt` and the wrap options) and the artwork's inputs, its body shown at `\body`. A `\let` string or number is shown as text: `\edition`. A `\let` outline is drawn, with placement and paint options only: `\badge(x: 5mm, fill: sand)`; it joins a `\union`, `\intersect` or `\subtract` the same way. A `\command` is called. A value of any other kind written as a command is an error. In option values names stay bare, `fill: rust`, `decorations: [folio]`, and a call is written only to give inputs: `[\header(tone: rust){Results}]`.

**Bodies.** Each command's body is one kind:
- blocks (paragraphs and block commands): the text owners `\paginate`, `\story` and a frame with its own text; the block containers `\block`, `\item`, `\quote`, `\footnote`, `\endnote` and `\cell`;
- inline text: `\heading`, `\caption`, `\emph`, `\strong`, `\strike`, `\underline`, `\color`, `\format`, `\link`, `\nobreak`;
- visual children and stories: `\page`, `\spread`, `\group`, `\artwork` (a story there is local to it);
- one visual or one block, and an optional `\caption` above or below it: `\figure`;
- rows, and an optional `\caption` before or after them: `\table`; cells separated by `|`: `\row`;
- path segments: `\path`; shapes: `\union`, `\intersect`, `\subtract`; literal text: `\verb`, `\verbatim`; Lua: `\command`, `\lua`.

Visual objects and tables may also appear in text, where they are anchored: a visual is `inline` unless its `anchor` says otherwise, and figures and tables default to `above`. A `\frame` appears only among visual children. A command where its parent's body does not admit it is an error at the command.

**Paragraphs.** A blank line ends a paragraph, and nothing else does: where a source line breaks never matters. A block written among a paragraph's lines sits inside it, and the paragraph continues after it with no first-line indent and no space before; a block between paragraphs stands alone. `\equation`, `\list`, `\quote`, `\verbatim`, `\figure`, `\table` and an inserted `\page` or `\spread` may sit inside a paragraph. `\heading`, `\block`, `\contents` and `\endnotes` may not: text before one in the same paragraph is an error, and the lines after it start a new paragraph. For PDF tags a block inside a paragraph is a sibling block, and the text after it is a paragraph marked as continuing the one before. A blank line inside an inline command is an error.

**Breaks and sides.** A paginate starts on a new page. A break the current position already satisfies does nothing: `break-before: page` at the top of a page adds no page, and `break-before: right` on a paginate's first heading opens the paginate on a right page. Without a binding, pages have no sides: `left` and `right` decorations and breaks are errors, though spreads still place pages side by side. A side break may insert one blank page, which carries no decorations. `space-before` is dropped at the top of a column, frame or page, except after an explicit page break, so chapter openers keep it.

**Coordinates and angles.** The origin is the top-left of the parent and y runs downwards. A page's origin is its trimmed top-left corner; bleed and slug lie outside it. In a spread, bleed exists only on the spread's outer edges, so `area: bleed` on one of its pages stops at the spine. A spread's origin is its top-left. A shape's own coordinates have their origin at its `x` and `y`; `\line(to:)`, `\move` and `\to` points are in them, and a path's first outline starts at its origin. In a group, `fit` scales and places the children into the group's box; `clip`, `mask` and `wrap` geometry are in the group's coordinates after fitting; then the group's transform applies to all of it, so a clip turns with its group. A gradient spans its object's bounding box. Decoration artworks are in page coordinates. Angles follow InDesign: 0° points right and positive angles turn counter-clockwise, for rotation, skew and gradients alike. Shadow offsets are in page space. `matrix` uses the y-down convention of PDF and SVG.

**Anchored objects.** An object at `top`, `bottom` or `above` that does not fit in the column where its anchor falls forces a column break before its anchor line, leaving that column short; one taller than a column is overset, an error. A short frame anchored `outside` or `inside` sits in that margin, one `gutter` of the text area (4 mm by default) away from it, its top at the anchor line. `outside` and `inside` objects affect text only through wrap.

**Wrap.** A wrap affects text on every page its outline overlaps (spread children reach both pages): frames and paginate text areas, whatever the paint order, except frames inside the wrapping object itself; `wrap-ignore: true` on a frame opts out. Decorations' wraps apply to their pages. An anchored object's wrap pushes the text around its anchor. Wraps add up: text avoids every outline that has one. `wrap: bounds` is the object's visible box after clipping; `wrap: outline` is its clip outline if clipped, else its shape or the union of its children's. A wider contour is given explicitly as geometry. An auto-size frame whose size depends on a wrap that depends on it is an error.

**Names.** Declarations (the names a `\let` lists, `\style`, `\artwork`, `\command`) share one namespace, and element ids (frames, stories, paginates, pages, headings, figures, equations, tables) another, per document and its included files; ids inside an artwork are private to it. `name.field` reads a record field; `house.name` reads a library name; a declared name and a `\use` may not share a name. A name that equals a symbol an option admits, such as `center` or `black`, is an error only where it is used in that option. Declarations may come in any order; cycles are errors. Identical `\use` declarations (same id and file) are one; `\document` is allowed only in the main file.

**Inputs.** An `inputs:` entry is a value (the default; its type is the input's type), a type name (the input is required) or `\choice([a, b, …])` (one of those values; the first is the default). A plain list is a list-valued default. Type names are a closed, reserved set: `length`, `percentage`, `angle`, `number`, `integer`, `string`, `boolean`, `symbol`, `color`, `paint`, `geometry`, `content`, `list`. An artwork's inputs may not use the options of a use: `x`, `y`, `anchor`, `layer`, `style`, `alt`, `rotation` and the wrap options are reserved. A command's inputs are Lua locals: a Lua keyword, `body`, `doc`, a unit constant (`mm`, `pt`, `cm`, `pc`, `em`, `inch`) or a second name equal once hyphens read as underscores is an error, and a command has at most 128 inputs.

**Counters.** `numbering` is a style name, which gives the kind's default label, or a format string, the label itself. In a format, `{n}` is this counter in arabic figures, or in a style it names: `{n:i}`, `{n:I}`, `{n:a}`, `{n:A}`, `{n:*}` (symbols); `{1}`…`{6}` are the current heading numbers, each in its own counter's style; `{p}` is the parent list item's label and `{tab}` a tab. A page format may put text only before the number. Tables number themselves; each figure kind has its own counter.

**Maths.** Inside `\( … \)` and `\equation` the notation is a closed set of TeX maths, with its own names: letters and digits, operators and relations, `^` and `_` (one character or a `{…}` group), `\frac`, `\sqrt`, `\binom`, sums, products and integrals with limits, Greek letters, `\text{…}`, `\operatorname{…}`, `\mathrm`, `\mathbf`, the accents `\hat`, `\bar`, `\vec`, `\dot` and `\tilde`, `\left` and `\right` delimiters, and the `pmatrix` and `bmatrix` environments written `\begin{…}` … `\end{…}`, inside maths only. Litryn commands do not apply inside. In an `\equation`, `\\` breaks lines and `&` aligns them; the equation has one number, at the right and vertically centred, which its lines share. The face comes from `math-font`.

**Scripts in prose.** `^` and `_` act only before a `{…}` group: `H_{2}O`, `m^{2}`, `1^{st}`. Anywhere else they are ordinary characters, so file names, web addresses and snake_case words stay as written. They use the font's OpenType superior and inferior glyphs, synthesized when it has none. Bookmarks, running heads and search use the plain characters.

**Verbatim.** `\verbatim` drops the line break after `{` and before `}` and removes the indentation its lines share, so it can be indented in the source; tabs align to `tab-size`.

**Fonts.** `\font("House Serif", file: "…", weight: 400, italic: false)` declares one face; `weight` (100–900), `italic` and `width` match `font-weight`, `italic` and `font-width` exactly. A variable font declared once without `weight` covers its weight range; `\font(…, width: 75%)` declares a condensed face or width range. Bold and italic are never synthesized: a missing face is an error, with no fallback to another family. Superscripts, subscripts and small capitals use the face's OpenType features and are synthesized when it lacks them. `language` controls hyphenation and locale shaping only; hyphenation exceptions are listed by language on `\document`. A placed PDF must embed its fonts, and SVG text must use declared fonts.

**Defaults and conflicts.** Where no default means anything, the option is required: `\story(through:)`, `\line(to:)`, a drawn rectangle's or ellipse's `width` and `height`, `default-layer` with `layers`. `fill` and `stroke` default to `none`, except a `\line`'s black stroke. Every line width defaults to 1pt. Conflicts are derived from the reference: an option documented "instead of X" excludes X; one documented "with X" needs X (`content-align` with `fit` or `arrange`, `wrap-side` with `wrap`, `path-…` with `along`). A conflict is an error at the call.

**Errors and warnings.** Errors block export and compiling: syntax, an unknown name or option, a property no command has, a style setting an identifying or element-only option, a wrong type, a conflict, a `\heading`, `\block`, `\contents` or `\endnotes` inside a paragraph, a value that cannot be used as a command written as one, table rows with different cell counts, a side without a binding, a missing file or font, a Lua failure or a result of the wrong kind, untrusted Lua at output, overset or unplaced text, and references that do not settle. The editor still shows everything that does not depend on them and marks the rest. Warnings never block: a low-resolution image, an empty frame, an unused style, a shape with no paint, a property the element lacks, a frame grown beyond the bleed, a blank page before a root spread.

**Page references.** `\ref(…, show: page)`, `\page-number` in flowing text and the page numbers of `\contents` are laid out with their final values: composition repeats until they stop changing. If they have not settled after four passes, it is an error at the first unsettled one.

**Reading order.** Text is read in page order: a paginate at its position; a root story at its first frame's position in page order (frames on one page in source order); a frame with its own text, and a story local to a page, at its page. Artwork and decoration text, and non-printing layers, are not in it. `\document(reading-order: [...])` moves the listed owners to the front, in that order; the rest keep their page order after them. Numbering and PDF tags use this one order.

**Non-printing layers.** Content on a layer named in `non-printing` lays out normally, wraps included, but is not painted in output, not tagged, and cannot be a reference target.

**The release and the document's identity.** The Litryn release (its bundled fonts, hyphenation patterns, shaping and line-breaking data) is chosen in the editor or project settings and passed to `litryn compile --release 2026.1`, as a LaTeX user chooses a compiler; it is never written in the document. The source and the chosen release decide the output: the same release gives the same pages on every machine. The document's identity (its title, author, description and keywords) is part of its output, written into its PDF.

## 13. Open questions

None at present. Index, citations, conditional text, GREP and nested styles, data merge and
live captions are the next designs.
