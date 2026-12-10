# Iteration 12 against the current engine: capability matrix

Status: an analysis, not a contract. It compares the target design in `docs/LANGUAGE_12.md`
(with the reference lists `commands.mjs` and `types.mjs` in the language notebook) against what
the engine on branch `master` implements, as stated by the current contracts and confirmed
in source where they were unclear. It changes no requirement. STATUS and the owning contracts
remain the authority on current behaviour.

## Classes

| Class | Meaning |
| --- | --- |
| SAME | Exists with the same spelling and meaning. It is listed so that the other counts stay honest. |
| RENAME | Exists with the same capability under another spelling. The current spelling and its owner are given. |
| GRAMMAR | Needs only parser or lexer work; the consumer already exists. |
| PARTIAL | Exists in part. The row says exactly what exists and what is missing. |
| ABSENT | No engine support. The row names the subsystem that would own it. |
| REMOVED | A current feature the target drops, and what replaces it. |
| DONE | A target form built since this analysis; the class names its slice. |

Sizes, used for absent and partial work only: **S** is days, **M** one to three weeks, **L** one to
two months and **XL** more than that. Each size counts the engine, the editor planners and the
evidence, because AGENTS requires all three before a capability counts as delivered.

## Summary

Counted from the tables below (sections 1 to 12, recounted after R). Each command, option or
property family is one row, and so is each removed current form. There are 360 rows in all. A
row's class is its state now: DONE names the slices that built it, PARTIAL (with the slices
that built its part) says exactly what is pending, and ABSENT is not started. A pending part
names its STATUS row where STATUS records it, and a part the maintainer deferred names its
[ROADMAP](ROADMAP.md) item. SAME rows matched the target from the
start. Every RENAME and GRAMMAR row has been built, and every REMOVED row records whether the
old spelling remains (R).

| Class | Rows |
| --- | --- |
| SAME | 97 |
| RENAME | 0 |
| GRAMMAR | 0 |
| PARTIAL | 79 |
| ABSENT | 26 |
| REMOVED | 56 |
| DONE | 102 |

Three of the REMOVED rows are in sections 1 and 3; the other 53 are section 12. Section 12 lists
every current form the target drops, so it also repeats the old side of respellings that the
earlier sections count under their target forms.

Each of the 62 target commands gets one overall class from its rows: DONE when every row is
built or SAME, PARTIAL when one is partial or absent.

| Overall | Count | Commands |
| --- | --- | --- |
| SAME | 12 | `\lua`, `\group` (neutral), `\emph`, `\strong`, `\strike`, `\space` (plain), `\newline`, `\item`, `\caption`, `\move`, `\to`, `\close` |
| DONE | 19 | `\use`, `\format`, `\verb`, `\link`, `\story`, `\heading`, `\page-number`, `\page-count`, `\body`, `\choice`, `\tint`, `\underline`, `\color`, `\nobreak`, `\quote`, `\table`, `\row`, `\cell`, `\equation` |
| PARTIAL | 31 | `\document`, `\let`, `\style`, `\font`, `\artwork`, `\command`, `\paginate`, `\page`, `\spread`, `\include`, `\frame`, `\image`, `\rectangle`, `\ellipse`, `\line`, `\path`, `\union`, `\intersect`, `\subtract`, `\linear-gradient`, `\radial-gradient`, `\block`, `\tab`, `\verbatim`, `\list`, `\ref`, `\figure`, `\contents`, `\footnote`, `\endnote`, `\endnotes` |
| RENAME, ABSENT | 0 | |

The engine's strengths line up with the target in three places:

- exact values;
- the ordered visual tree, with transforms, clips and alpha masks;
- threaded frames with multi-column flows, and native typography with paragraph and line
  composers, hyphenation, expansion and protrusion.

The long-form features of slices B and C (the page model, counters, colour, typography, tables,
notes, anchored objects, wrap, placement, books, effects and maths) are built, each with the
pending parts its rows name. What is left is breadth. Constructs the maintainer deferred are
listed in [ROADMAP](ROADMAP.md#language-12-deferrals), not here.

### Biggest absent capabilities

| Capability | Size | Why |
| --- | --- | --- |
| Wrap round two, and structures in shaped and path frames | L | W1 to W3 wrap drawn shapes, images, groups and uses in a page's tree, groups, artworks and decorations, by box or `outline` (LANGUAGE "Text wrap"); S1, S2 and T1, T2 set text in shaped frames and along paths. Left: a wrap on an object written in text and a frame's own wrap; lists, drop caps, first lines, balance, tables, lanes, spans and the grid beside a wrap (refused, W5c); footnotes, tables, lists, lanes, spans, the grid and drop caps in shaped and path frames (3122). Each gives lines their own measures, which meets the optimizer's limits on unequal measures (STATUS "Current limits", Outstanding 3). |
| Lua results of other kinds in options, Lua-valued calls read after the graph, and artwork inputs beyond lengths, colours and paints | M | Lua-valued numbers, lengths, percentages and angles stand in fields the graph reads, run before the build once trusted (G7d, COMMANDS "Lua-valued options"); a `string` or `color` result in an option, such a call in a Content option or a text command's argument, and an artwork's angle, string, choice, list and outline inputs remain. |
| Character transforms, variable fonts and OpenType leftovers | L | OpenType features reach the shaping key (C4a). `baseline-shift`, the scales, `slant`, small-caps synthesis, `caps: all`, `features`, numeric `font-weight` and `font-width` do not, and "Variable and color fonts are refused when opened" (LANGUAGE "Fonts"). Scales, slant and stroke change paint and caret geometry. |
| Justification, hyphenation and keeps | M | Desired glyph scaling, `start-justify` and its kin, the hyphenation word rules and `hyphenate-exceptions`, `keep-together`, `keep-with-next` as a line count, and `em` leading and indents (EDITOR_TYPOGRAPHY, LANGUAGE "Indents"). |
| Counters and figures | M | C2 built numbering styles and formats, `start` and page labels. Left: `reset-at`, `number-style`, `{tab}`, figure kinds with their counters and lists of figures, figure styles, and a figure's block body (LANGUAGE "Numbering, logical order and the outline", "Figures"). |
| Sides, spreads and layers | M | Binding, sides, spreads and layers exist (B3f-4, B3f-5), with side breaks and their blank page (G3b), a spread in a paginate's text, bleed only on a spread's outer edges, layers in a spread, an artwork on several layers, a layer hidden or locked across pages and spreads side by side in the editor (G3c; AUTHORING "Visual composition"). |
| Anchored objects | M | `anchor` on figures, tables (`above`) and sized groups (A1 to A4, LANGUAGE "Anchored objects"); an artwork's use written directly in text stands in its line (G6c, gate pending; another `anchor` on it refused at the use). Refused where written: an inline object in a heading, caption, note or table, an anchor on an image or drawn shape, top or bottom on a table or beside footnotes, header or footer rows, lanes, spans, the grid or balance, and a margin note with a caption. |
| `\let` beyond quantities and warnings | M | `\let` names quantities, colours, lines, geometry, strings, records and lists, `card.width` reads a field and `\edition` shows a string (G1d). Warnings have a channel (G1e): shape with no paint, unused style, frame beyond bleed, empty frame; a PNG, JPEG or TIFF printing under 150 ppi as placed warns (4015, G10 I8). |
| `\include` (the rest) | M | I1 to I3: composition, nested includes, editing the main file's content in its book's preview by an audited allowlist, an included file opened within its book, Lua under one grant (LANGUAGE "Books: included files"). Left: a book-level transaction (an edit changing several files), incremental composition, the edit kinds the allowlist still refuses. |
| Notes leftovers | M | Footnotes are placed per column and endnotes collected (N1, N2; LANGUAGE "Notes"). Left: `reset-at: page`, raised marks, endnotes collected from another text, and a note's text with a drop cap, break, table, lanes or span (3090). |
| Lua and library parity | M | Lua has no visual or note constructors (LUA_RUNTIME); maths is `doc.math` and `doc.equation` (G7b, gate pending). A library's styles take every text property and its values of every kind arrive by `\use` (G7a, gate pending); its outlines are used by qualified name (G7c, gate pending); its styles' paragraph box and object styles stay its own (LANGUAGE "Project-local libraries"). |
| Paint and page box leftovers | M | `strike` and `overline` as lines, column rules outside tables (LIVE_PUBLISHING "Print colour"; STATUS C5e). `paper:`, `slug`, per-edge `bleed` and `area:` on groups exist (STATUS G3). |
| Release selection, trust rendering | M | Bookmarks and Note and Span tags are written (G7e, LIVE_PUBLISHING "Tagged PDF profile"); `--release 2026.1` selects the bundled data compile composes with (no editor chooser while a build carries one release); an untrusted page renders each Lua call as a **Needs trust** block and is never exported (EDITOR_QUICKSTART "Extension authority"). |

## 1. Syntax and values

| Target form | Class | Current form / evidence | Notes |
| --- | --- | --- | --- |
| Subject first without its name, `\style(body, …)` | SAME | Every command with a subject reads it first and only there: `\style`, `\artwork`, `\command`, `\font`, `\use`, the ids of `\paginate`, `\page`, `\story`, `\frame`, `\heading` and `\figure`, the targets of `\ref`, `\link` and `\contents`, and `\image`, `\color`, `\format`, `\block` and `\space`; its name (`id:`, `to:`, `of:`, `file:`, `family:`, `library:`) is an unknown option (LANGUAGE "Commands and explicit computation"). A frame holding its own text needs no id; `\group`, `\image` and the drawn shapes (`\rectangle`, `\ellipse`, `\line`, `\path`, `\union`, `\intersect`, `\subtract`, a declared outline drawn by name) have none (`id:` on any of them is an unknown option, and each is `#N` in the editor and SDK). | `\equation`, `\table`, `\tint`, `\include`, gradients and `\choice` get their subjects with those commands. |
| Named options, unordered; duplicate is an error | SAME | GRAMMAR "Values": duplicates preserved for consumer diagnostics; native schemas refuse them. | |
| At most one body after name or options; anything after is text | DONE (R1b-3, R12) | One options list, then at most one body; a group after it in text is the located syntax problem `BARE_GROUP` (GRAMMAR "Commands and attachment"). | Multi-input generic calls are removed (section 12). |
| Attachment only when adjacent (`\ref(wall) (above)`) | SAME | GRAMMAR "Commands and attachment". | |
| Empty body `{}` ends any command before text | DONE (A7, R11, R13) | After every command that takes no body, an empty `{}` means nothing and ends its name; after a call written as an option value it stays a token of the call (GRAMMAR "Commands and attachment"). | |
| Literal group `[[…]]`, `[=[…]=]` as body or option value; `[[` in prose is text | SAME | GRAMMAR "Literal groups". | |
| Comments: `--` anywhere on a line in code (root, options, visual bodies, lists, rows) | DONE (A1) | In code (the root, option lists and the bodies of `\page`, `\spread`, `\group`, `\artwork`, `\list` and `\table`) `--` opens a comment anywhere on a line (GRAMMAR "Comments and Lua"). | |
| Comments in text: only a line starting `-- ` (with a space) | DONE (A1) | In text `--` opens a comment only as a line's first text and only before a space, tab, line ending, end of input or long-comment opener (GRAMMAR "Comments and Lua"). | The editor encoder writes a line-start `--` as `\--` (row `\--`). |
| Long comments `--[[ … ]]` | DONE (G1c) | There are none: every comment ends with its line; in code `--[[` opens a line comment, and in text a line beginning `--[[` is prose (GRAMMAR "Comments and Lua"). | Decided as LANGUAGE_12 §2 says (maintainer, 29 November 2026; [ROADMAP](ROADMAP.md#open-decisions)); test fixtures respelled with line comments. |
| `\-` discretionary hyphen | DONE (C4d) | `\-` lowers to U+00AD, a break with hyphenation on or off; a word holding one breaks only there. | |
| `\--` writes two hyphens | DONE (C4d) | The escape `\-` followed by a hyphen writes the first of two hyphens; the encoder writes a line-start `--` as `\--`. | |
| Escapes `\\ \{ \} \^ \_ \|`; `\` before other punctuation writes it | SAME | GRAMMAR "Prose and Content": backslash plus ASCII punctuation is a literal escape. | |
| `\(` … `\)` inline maths | DONE (M2) | One object of its line, set in the release's maths face ([LANGUAGE](LANGUAGE.md#maths)), in notes, tables, headings and captions too; refused in prose scripts. | |
| `^{…}` and `_{…}` in prose | DONE | Fixed wrappers set with the face's `sups`/`subs`/`sinf` glyphs or synthesized ([LANGUAGE](LANGUAGE.md#scripts-in-prose)); Edit → Superscript, Subscript. Nested scripts refuse. | |
| `\|` separates cells inside `\row` | SAME | Directly in a `\row`'s body a `\|` is a `CELL_SEPARATOR` node ending the cell's paragraph, decided from the built-in name and kept in reparse checkpoints; elsewhere it is text and `\|` writes one; typed into a bare cell it is written `\|` (GRAMMAR "Table cells"; T1). | A blank line in a bare cell is refused: a cell of paragraphs is a `\cell`. |
| Brace-literal bodies of `\verb`, `\verbatim` (and `\equation`): nothing inside is markup, braces only nest | DONE (A4) | After `\verb`, `\verbatim` and `\equation` a `{` opens a literal body: braces only nest, commands, comments and backslashes are data, and the line break after `{` and before `}` belongs to the delimiters (GRAMMAR "Literal groups"). | The dedent rule is `\verbatim`'s (section 5). |
| `$` is ordinary text | SAME | GRAMMAR "Prose and Content". | |
| Blank line separates paragraphs; one line break is a space | SAME | GRAMMAR "Prose and Content"; WHITESPACE. | |
| A block inside a paragraph's lines sits inside it; `\heading`, `\block`, `\contents`, `\endnotes` may not, and text before one is an error | DONE (R13, G1c) | `\list`, `\verbatim`, `\equation`, `\quote`, `\figure` and `\table` stand anywhere in a paragraph, within a line or on lines of their own, one PDF either way; the text after one with no blank line between continues the paragraph (no first indent, no space before, no drop cap or first-line style) and is tagged a `P` with the user property `Continues`; a `\heading`, `\contents` or `\endnotes` after text of its paragraph on any line is refused where it stands (LANGUAGE "Blocks inside a paragraph"; R13, G1c). |  |
| Strings: `\" \\ \n \t \u{…}` | SAME | GRAMMAR "Values". | Current also has `\r` and `\0` (section 12). |
| Numbers without exponents; `.5` invalid | REMOVED | Signed exponents are admitted (GRAMMAR "Values", QUANTITIES "Literal spelling"). | Replaced by plain decimals. Done (R audit): the old spelling is unknown. |
| Units `mm cm in pt pc em` | SAME | QUANTITIES "Unit semantics". | |
| Angle unit `deg` | DONE (G1c) | An Angle is its own quantity kind (QUANTITIES "Arithmetic and outcomes"): a group's `rotation` and `skew`, a cell's `rotation` and a linear gradient's `angle` take one and nothing else; every other field refuses it where written (`columns: 2deg`), and a plain number is no angle (`rotation: 30` and `skew: 20` refuse). | Lua, which has no angle unit, gives a generated cell's turn in degrees as a number. |
| `fr` share in table column widths | SAME | Read from `column-widths`' own spelling: `fr` columns share exactly what the lengths and percentages leave, each edge rounded once (LANGUAGE "Tables"; T1). | Not a quantity unit: `2fr` anywhere else is an unknown unit, and `fr` takes no arithmetic. |
| Exact arithmetic; `*` and `/` before `+` and `-`; parentheses group | SAME | QUANTITIES "Arithmetic and outcomes"; GRAMMAR "Values". | |
| Binary `+` and `-` need spaces | DONE (G1c) | A binary `+` or `-` without a space on each side is the located syntax problem `OPERATOR_SPACING` (GRAMMAR "Values"). | Decided as LANGUAGE_12 §2 and §12 say (maintainer, 29 November 2026; [ROADMAP](ROADMAP.md#open-decisions)). |
| Percentage × length is a length | DONE (R1b-1) | Ratio × Length is a Length: `50% * 10cm` is `5cm` (QUANTITIES "Arithmetic and outcomes"). | A length plus or minus a percentage is a type error (the Relative kind is gone, section 12). |
| Length / length is a number | SAME | Proportional pairs give a Scalar. | |
| Record `(top: 2mm)`; grouping `(a + b) * 2` | SAME | GRAMMAR "Values". | |
| Empty record `()` | DONE (A5) | `()` is the empty Record (GRAMMAR "Values"). | The old spelling `(:)` is unknown (R audit). |
| Lists `[a, b]`, trailing comma | DONE (A5) | `[a, b]` is a list, `[one]` a one-element list and `[]` the empty one; a parenthesised value list is invalid (GRAMMAR "Values"). | `[[` and `[=` at a value start always open a literal group, so a list whose first element is a list is written `[ [1, 2], [3] ]`. |
| Bare `true`, `false`, `none`, symbols | SAME | GRAMMAR "Values". | |
| Call as a value: `clip: \ellipse(…)`, `for: \heading(level: 2)`, `fill: \tint(…)` | DONE (A8) | A command call may stand where a value goes, and each receiving option decides which calls it admits (GRAMMAR "Values"): geometry calls in `clip:`, `shape:` and `along:`, `\tint` and the gradients in paints, `for: \heading(level: 2)`, value functions in arithmetic. | |
| `house.body`, `\tide.round` qualified names | SAME | LANGUAGE "Project-local libraries". | |
| `card.width` reads a record field | DONE (G1d) | `name.field` reads a field of a record a `\let` declares where a number belongs, evaluated where it is read; a missing field, or a field of a value that is no record, is problem 3173 where it is written; a value and a `\use` library may not share a name (3174), so `house.body` stays the library's (QUANTITIES "Shared values"). A field may hold a colour, a line or a string, and a library's record reads `house.card.width` (G7a, gate pending). | A field read as a list. |
| Name tokens: letters, digits, hyphens; a hyphen continues only before a letter or digit | DONE (G1c) | Letters, digits and hyphens, from a letter; a hyphen continues a name only before a letter or digit; `_` is no name character (`src/command_names.c`, the lexer; GRAMMAR "Commands and attachment"). | Examples with underscored names were respelled with hyphens (PDFs byte-identical). |
| A declared name written as a command uses it (`\tag(x:)`, `\edition`, `\badge(…)`, `\gutter(2)`) | PARTIAL (B1, B3e-1, C5a-2) | A `\command` is called by its name, a native value function is a value (`\gutter(2)`, B1), an artwork is placed by writing its name (B3e-1) and a declared outline is drawn by its name (C5a-2). | A declared string or number written as text (`\edition`) is built (G1d). |
| Option classes: property, identifying, element-only; a style setting a non-property is an error | DONE (B2, G2a) | One registry names every property and the owner reading it; identifying options (`level`, `kind`) and element-only ones (`id`, `x`, `y`, `width`, `height`, `start`, `style`, `column-widths`, …) are named beside it, and a style setting either is problem 3167 at that option; a property written on a heading, list, item, caption or quote, or a text property on a link or `\verb`, is the element's own option, first in the cascade (LANGUAGE "Named styles"). | A property an element lacks is refused, not warned (the warning channel, G1); property options on figures, tables, equations, notes and contents; object styles (Q6). |
| Records merge by name through the cascade | PARTIAL | Merging by part exists for the justification ranges and line records (by part, over the default or inherited line), margins (by edge, B3f-2), decorations (by key), corners and box edges (C5c, C5d), and shadow and glow over their defaults (E2). | Insets elsewhere (a frame's `inset` is one length) and records through object styles. |
| Conflicts derived from the reference ("instead of", "with") | PARTIAL | Hand-coded per field, for example `matrix` alone, a group's `fit` with its box, and an image's `width` with `height` (AUTHORING "Coordinates", "Images"). | |
| Errors block export; warnings never block | PARTIAL (G1e) | A ready graph's warnings never block: a shape with no paint, an unused style, a frame on its page past the bleed and a frame whose story holds no text and, from the composed scene, a PNG, JPEG or TIFF printing under 150 ppi as placed (4015, G10 I8), located, through `litryn compile` stderr, the live session's problem list (codes 4000 + kind, shown as warnings apart from errors) and the existing problem record; compile also warns where `hyphenate` meets a language with no patterns (LIVE_PUBLISHING "Native preflight and proof services"). Compatibility identities warn (STATUS "Working capabilities"). | A frame grown past the bleed by auto-size, the hyphenation warning in the editor; a frame with no owner stays a refusal (every later stage places a frame through its story). |
| Two namespaces: declarations (`\let`, `\style`, `\artwork`, `\command`) and element ids | PARTIAL (C5a-2, G2a) | Declarations share one namespace: a `\let` value (an outline among them), a named style, an artwork, a command and a `\use` named alike are problem 3168 at the later declaration (LANGUAGE "Named styles"). Element ids keep separate namespaces for pages and paginates, texts, placed objects and labels (AUTHORING "The root"). | One namespace of element ids; a name equal to a symbol an option admits (a `\let` named `bounds` beside `clip: bounds`) is not refused where it is used (names, G1). |
| Declarations in any order; cycles are errors | SAME | AUTHORING "The root"; QUANTITIES "Shared values". | |

## 2. Declarations

| Target form | Class | Current form / evidence | Notes |
| --- | --- | --- | --- |
| `\document` | PARTIAL | `\document(…)` holds document-wide defaults and creates nothing: `style`, the page settings every producer inherits, `binding`, `first-page`, `layers`, `default-layer`, `non-printing`, the baseline grid, `cmyk-profile`, `reading-order` and the identity (AUTHORING "The root"). | Absent: `column-rule` and `hyphenate-exceptions` (rows below). |
| `\document(size, width, height, margin, bleed, columns, gutter, column-rule, numbering, decorations)` as producer defaults | PARTIAL (B3f-2, C2a) | Every one but `column-rule` is every producer's default, nearest wins: margins merge by edge and decorations by key (AUTHORING "Paginate and page order"); `numbering` from C2a. | `column-rule` is absent everywhere outside tables. The target's default paper (A4) and gutter (4mm) are not adopted (STATUS B3f-2). |
| `\document(slug)` | DONE (G3a) | Insets from the trim on every page; the PDF's MediaBox and CropBox reach the farther of bleed and slug on each edge, BleedBox the bleed; Edit pages writes it (AUTHORING "The page box"). | |
| `\document(binding, first-page)` | DONE (B3f-5) | `binding: left \| right \| none` and `first-page: right \| left` give every page a side from its place in page order (AUTHORING "Visual composition", Binding and sides). | Side breaks are a row of section 3 (G3b). |
| `\document(layers, default-layer, non-printing)` | SAME | Declared layers bottom first, `layer:` on top-level children, and `non-printing:` (AUTHORING "Document layers", "Non-printing layers"). | An artwork painting on several layers is pending. |
| `\document(style: id)`, the root of text inheritance | DONE (B2) | `\document(style: body)` names a declared style, the root of text inheritance (LANGUAGE "Root configuration and values"). | The old inline record is unknown (R audit). |
| `\document(reading-order: [...])` | DONE (B3b) | Reading order is page order (a paginate's text at its first page, a story at its first frame); `reading-order:` moves the stories it lists to the front, and a story placed nowhere is not read (AUTHORING "The root"; STATUS B3). | |
| `\document(baseline-grid, baseline-grid-start)` | SAME | A positive length and a start from zero: grid lines down every frame from its columns' top, the lines of every column level (LANGUAGE "Baseline grid"; VALUE_MATRIX); Document typography's Baseline grid fields write them. | A grid relative to the page or the top margin; a frame's own grid; showing the grid in the editor. |
| `\document(paper)` | ABSENT | | Paint (S). |
| `\document(cmyk-profile)` | SAME | A project `.icc` or `.icm` file located as a font is, its header a CMYK ICC profile's (problems 3074 to 3076), embedded in the PDF as its output intent, characterising the DeviceCMYK that CMYK, the page's black and spot fallbacks are in; Export's Choose CMYK profile… writes it (AUTHORING "Colours", LIVE_PUBLISHING "Print colour"). | A `sha256:` pin has no spelling; removing it is a Source edit. |
| `\document(hyphenate-exceptions)` | ABSENT | Liang packs en-us and da only (EDITOR_TYPOGRAPHY "Refinement settings"). | Hyphenation provider (S). |
| `\document(title, author, description, keywords)` | DONE (C1) | Written into every exported PDF's Info, with `/DisplayDocTitle`; Export → Document identity writes each field (LANGUAGE "Root configuration and values"). | |
| `\let(name: value, …)` | DONE (G1d) | Several names per call, each a quantity expression, a colour, a tint, a gradient, a line, a geometry call (an outline drawn by writing its name as a command), a string, a record or a list (VALUE_MATRIX `value`; QUANTITIES "Shared values"; AUTHORING "Geometry values and clipping"); the Shared values panel lists and edits each. | A string holds at most 255 bytes. A list is kept as written: no field reads one yet. |
| `\style(id, for, base, …properties)` | PARTIAL (B1, B2) | `\style(name, for:, base:, …)` with every property flat from one registry (LANGUAGE "Named styles"). | Object styles are absent (row below). |
| `\style(…, base:)` chain; a cycle is an error | SAME | EDITOR_TYPOGRAPHY "Source scopes". | |
| `\style(for: …)` with specificity | DONE (B2, C2b) | `for:` names `\heading`, `\list`, `\caption`, `\link`, `\verb`, `\verbatim`, `\contents`, `\quote`, `\figure`, `\footnote` or `\endnote` with its identifying options; the more specific style wins per property (LANGUAGE "Named styles"). | A `for: \figure` style holds `numbering:` only, waiting for figure styling (section 6). |
| Object styles (`style:` on frames, shapes, groups, tables) | DONE (G2b) | A frame's, drawn shape's or group's `style:` and `for: \frame` (and each shape's and `\group`'s) styles give, per property, what the object does not write, through `base:`; fill, stroke, corner, a frame's inset, columns and gutter, a shape's overprint, a group's opacity, blend and effects; two unrelated `for:` styles setting one property are problem 3169; the inspector's Object style writes `style:` (LANGUAGE "Named styles"). A table's `style` gives its cells text and its box (T1), and `for: \table` and `for: \row` style every table and row (G6f, gate pending). Wrap options (`wrap`, `wrap-gap`, `wrap-side`) through a shape's, group's, image's or artwork use's style and `for: \image` (G6f, gate pending; LANGUAGE "Object styles"). | `for:` an artwork's name, `style:` on an image or use written in text, `for: \cell`, figures, a frame's `vertical-align`, `first-baseline` and column rules, a library's object styles. |
| Library and document style precedence (later `\use` wins, the document beats libraries) | DONE (B2) | At equal specificity the document's styles beat a library's and a later `\use`'s beat an earlier one's (LANGUAGE "Named styles"). | |
| `\font(family, file, weight, italic, width, sha256)` | PARTIAL (B1) | `\font("Family", file:, weight: 400 \| 700, italic:, sha256:)` declares one real face (LANGUAGE "Fonts"). | `width`, numeric weights and variable fonts are absent. |
| Selection exact; no synthetic bold or italic, no fallback family | SAME | LANGUAGE "Fonts". | |
| `\use(id, file, sha256)` | SAME | `\use(house, file:, sha256:)`, the qualifier the subject (LANGUAGE "Project-local libraries"). | |
| Identical `\use` declarations are one | SAME | The same qualifier, path and pin twice are one `\use`; a repeated qualifier or path otherwise refuses at the second (LANGUAGE "Project-local libraries"). | |
| `\artwork(id, inputs){…}` | PARTIAL (B3d, B3e-1, B3e-2) | `\artwork(name, inputs: (size: 1in)){…}` holding drawn shapes, images, groups, uses and frames with their own text; used by name, as a mask source and as decorations (AUTHORING "Reusable compositions"; STATUS B3); a use written directly in text stands in its line at its natural size, and in a figure is its picture (G6b, G6c, gate pending). | Colour and paint inputs (a default or `color`/`paint` required) paint a drawn leaf's fill or stroke (G7c, gate pending); angle, string, choice, list and outline inputs, and a frame's paint, are pending (STATUS G7). |
| `\body` | DONE (B3e-1) | A use's body is the text of the artwork's frames whose whole text is `\body` (STATUS B3). | |
| `\choice([left, right])` | DONE (B1) | `\choice([a, b])` is an input's type, one of the listed symbols (COMMANDS "Declarations"). | |
| `inputs:` grammar: a default value, a type name, or a choice | PARTIAL (B1, G7c) | On `\command` every type name of §12, defaults of every kind that has a literal spelling (lists, RGB colours, angles) and `\choice`; colour, paint, outline and list arguments name the calling document's values (COMMANDS "Declarations"). | On `\artwork`, inputs other than lengths (row below). |
| `\command(id, inputs, subject, takes, returns){Lua}` | DONE (B1, B2) | `\command(name, inputs:, subject:, takes:, returns:){Lua}`, its body read with Lua's rules; `takes:` and `returns:` enforced at the call (COMMANDS "Declarations"). | A Lua result used as an option value is the row below. |
| `\command(…, value: expr)`, native value function | DONE (B1) | `\command(name, inputs:, value: expr)`: calls are values and arithmetic operands in fields, sizes and shared values, at most eight deep, with no trust or VM (STATUS B1; COMMANDS "Declarations"). | |
| `\command(…, returns: length\|color\|…)`, usable in options | PARTIAL (G7c, G7d) | `returns:` takes `visual` and every value type; such a call is refused in text before any Lua; a number, length, percentage or angle result stands in a field the graph reads, its Lua run before the build when trusted (untrusted: problem 3198 in `litryn compile`, a stand-in of its kind with warning 4010 in the editor), its arguments data no Lua computes (3197), a failure 3199, another kind 3037 (COMMANDS "Lua-valued options"). | Results of other kinds in options; such a call read after the graph (a Content option); a Lua visual constructor for `returns: visual`. |
| `\command(…, takes: inline\|blocks\|none)` | DONE (B1, B2) | `takes: none \| inline \| blocks`, enforced before any Lua runs (COMMANDS "Declarations"). | |
| `\lua{…}` shared helpers | SAME | Zero or one root `\lua{…}` per file (GRAMMAR "Comments and Lua"). | Its role changes: it holds helpers, no longer `doc.implement` bindings. |

## 3. Page model

| Target form | Class | Current form / evidence | Notes |
| --- | --- | --- | --- |
| `\paginate{text}` | PARTIAL (B3b) | `\paginate(id, …){text}`: its body is its text (AUTHORING "Paginate and page order"). | The id is still required; `\paginate{…}` without one is refused (STATUS B3). |
| `\paginate(id)` | DONE (B3b) | The subject names the paginate and its text (AUTHORING "Paginate and page order"). | |
| `\paginate(size: a4 …)`, named sizes | DONE (B3f-2) | `size:` names a paper: `a3`, `a4`, `a5`, `a6`, `b5`, `letter`, `legal` or `tabloid`, on `\paginate`, `\page` and `\document` (AUTHORING "Paginate and page order"). | |
| `\paginate(width, height)` | SAME | `\paginate(width:, height:)`, default 6in × 9in (AUTHORING "Paginate and page order"). | Target default is the document size (`a4`), not adopted yet: adopting A4 and a 4mm gutter is decided (maintainer, 29 November 2026; [ROADMAP](ROADMAP.md#open-decisions)), pending in the G5/G6 rebaseline commit. |
| `\paginate(margin: insets)` | DONE (B3f-2, B3f-5) | `margin:` is one length or a record of `top`, `right`, `bottom` and `left`, or `inside` and `outside` with a binding (AUTHORING "Paginate and page order"). | |
| `\paginate(bleed)` | DONE (B3f-2, G3a) | Insets, merged by edge with the document's; Edit pages writes one edge (AUTHORING "The page box"). | |
| `\paginate(columns, gutter)` | SAME | `\paginate(columns: 1–16, gutter:)`. | Gutter default is 0 today and 4mm in the target, not adopted (STATUS B3f-2). |
| `\paginate(column-balance)` | SAME | `column-balance: true` (VALUE_MATRIX `paginate column-balance`): with nothing overset, the columns of its last page take the least even height holding their lines, keeps kept and lines not broken again (LANGUAGE "Balanced columns"). | Column rules follow nothing yet (`column-rule` is absent). |
| `\paginate(column-rule)` | ABSENT | Column rules exist on tables only (T1). | Paint (S). |
| `\paginate(numbering, start)` | DONE (C2a) | `numbering:` a style or a format with `{n}`, `start:` the count at its first page; PDF page labels (LANGUAGE "Numbering, logical order and the outline"; STATUS C row). | |
| `\paginate(decorations: …)` | DONE (B3a, B3e-2, B3f-2, B3f-5) | `decorations: [name, …]` or `(first: […], rest: […])`, with `left:` and `right:` under a binding; an entry may be a call giving inputs and a body; the document's list merges by key (AUTHORING "The page tree", "Paginate and page order"). | |
| `\paginate(layer)` | DONE (B3f-4) | `\paginate(layer:)` moves its text to that layer (STATUS B3). | |
| `\page` or `\spread` inside a paginate, inserted after the page where it falls | DONE (B3e-4, B3f-1, G3c) | A `\page` or a `\spread` written in a paginate's text, also inside a paragraph or a `\block`, is placed after the generated page its position falls on; under a binding a spread waits for a left page (AUTHORING "Pages written inside a paginate", "Visual composition"). | |
| A paginate starts on a new page | SAME | A flow occupies its declaration position in page order (AUTHORING "Flows and page order"). | |
| `break-before: right\|left`; a side break inserts a blank page | DONE (G3b) | Under a binding a side break starts the next page of its side, after one blank page that paints nothing and is never source; problem 3175 without a binding (AUTHORING "Visual composition", side breaks; VALUE_MATRIX). | |
| Headings, numbering and references continue across producers | SAME | Numbering follows the reading order across stories (LANGUAGE "Numbering"). | |
| Settings inherit: `\document`, then `\paginate` or `\page`, then inserted pages; records merge by key | DONE (B3f-2) | Nearest wins: a margin record merges by edge and decorations by key; a page written in a paginate takes the paginate's paper, margins and bleed (AUTHORING "Paginate and page order"). | |
| `\page(id){…}` | DONE (B3a) | `\page(id, …){…}`, the id its subject (AUTHORING "The page tree"). | |
| `\page(size, margin)` | DONE (B3f-2) | `size:` or `width:` and `height:`, and `margin:` as on a paginate (AUTHORING "Paginate and page order"). | `area: margins` reads them. |
| `\page(bleed: insets)` | DONE (G3a) | Insets merged by edge from the document and its paginate, inside and outside by side; each edge extends BleedBox and the media there (LIVE_PUBLISHING "Native preflight"). | |
| `\page(numbering, start)` | DONE (C2a) | As on a paginate; a page's numbering is its own, else its paginate's, else the document's (STATUS C row). | |
| `\page(decorations)` | DONE (B3a, B3f-5) | `decorations: [...]` or `(rest: […])`, with `left:` and `right:` under a binding; a written page takes its paginate's unless it names its own (AUTHORING "The page tree"). | |
| `\page(x, y)` in a free spread | DONE (B3f-5) | In a `free` spread each page takes `x` and `y`, which no other page may (AUTHORING "Visual composition", Spreads). | |
| `\spread(arrange: row\|column\|free){pages, visuals}` | DONE (B3f-5, G3b, G3c) | Two or more pages in page order; its other children, in spread coordinates, paint over every page they reach, layer by layer; bleed only on outer edges; at the root or in a paginate's text; side by side in the editor; the blank page before a bound spread (AUTHORING "Visual composition", Spreads). | |
| `\story(id, through: [frames])` | DONE (B3c) | `\story(id, through: [frame, …]){text}` names its frames in thread order; `\frame` has no `story:` or `next:` (AUTHORING "Continuation"). | |
| `\story` takes no `style` or `composition` | REMOVED | `\story(composition:, style:)` (`src/publishing.c:1653`). | Replaced by `\block(name){…}` around the text. Done (R audit): the old spelling is unknown. |
| A story never continues onto generated pages | REMOVED | A frame chain continues into its flow (AUTHORING "Continuation"). | No replacement. GUI smart reflow adds pages and extends `through:`. Done: there is no `\flow`; text past a story's last frame is overset (AUTHORING "Continuation"). |
| `\include("file")` | PARTIAL | At the root, one project `.litryn` file spliced in place into one composed graph, each file keeping its own Source and origins; reading order, numbering, references and contents continue; nested includes (cycles and bounds refused, 3126, 3156); located refusals (3123 to 3126, missing and syntax problems); the main file's own content edited in its book's preview by an audited allowlist, another file's refused (`included`); an included file opened within its book; Lua in any file under one grant for the book (LANGUAGE "Books: included files"). | A book-level transaction (an edit changing several files), incremental composition, the edit kinds the allowlist still refuses. |
| Root reading order: producers in order produce pages in order | SAME | Declaration order defines page order (AUTHORING "The root"). | |
| Decorations: artworks painted on pages, keys `first`, `left`, `right`, `rest` | DONE (B3a, B3f-5, G3b) | `decorations:` paints each named artwork whole, in list order, before the page's content; `first`, `left`, `right` and `rest`, the most specific winning; `first` on a paginate's first page and every page a page break opens; a blank page carries none (AUTHORING "The page tree", Binding and sides, side breaks). | |
| Varying artwork by inputs, with no override syntax | PARTIAL (B3e-2) | Length inputs with defaults, each use giving its own (`\brand(rule: 2.5in)`); decorations take the defaults or a call's inputs (STATUS B3). | Inputs of other kinds (colours, text, choices). |
| Layers: declared order, `layer:` on top-level children, decorations per layer | DONE (B3f-4, G3c) | `\document(layers: [...], default-layer:)`; a page's or artwork's top-level children take `layer:`, each page paints layer by layer, a decoration's or a spread's children each in its own layer, a use whole in its own; Document layers hides or locks a layer on every page (AUTHORING "Layers"; STATUS G3). | Moving content between layers is a Source edit of `layer:`. |
| `non-printing: [layer]`: lays out, wraps, is not painted, not tagged, not a reference target | SAME | `\document(non-printing: [notes])`: lays out, shown in the editor, absent from PDF, SVG, facts and tags; a wrapped shape on it still wraps (W1); a reference to it refuses at the reference (AUTHORING "Non-printing layers"). | A story set partly on printing and partly on non-printing layers is refused (pending). |
| Page numbering styles, `start`, format `"A-{n}"` as a PDF page label | DONE (C2a) | `numbering:` styles and formats, `start:`, `/PageLabels` in the PDF; `\page-number` prints the label (STATUS C row). | |
| The release chosen as a tool setting (`--release 2026.1`) | PARTIAL (G7f) | `litryn compile --release NAME` composes with a release this build carries (`2026.1`): its default family's and maths face's bytes must be the files given, and `--json` reports its data (ROADMAP D8); an unknown release is a usage refusal. Four compatibility identities and `--expect-*` flags as before. | The editor and project settings offer no chooser while a build carries one release. |
| Export presets are not language | SAME | `--format`, `--pdf-standard x4` and the export dialog (its PDF/X-4 choice) are tool settings (EDITOR_QUICKSTART, LIVE_PUBLISHING "PDF/X-4"). | PDF/X-4 is written (G11); marks and other PDF/X versions are absent, out of language scope. |

## 4. Visual composition and paint

| Target form | Class | Current form / evidence | Notes |
| --- | --- | --- | --- |
| `\frame(id, x, y, width, height)` | SAME | `\frame(id:, story:, next:, x:, y:, width:, height:, inset:, gutter:, columns:, …)` (`src/publishing.c:1894`). | |
| `\frame(area: page\|bleed\|margins)` | PARTIAL (B3f-3, G3a) | `area:` places a frame, rectangle, ellipse or top-level group by that box of its page instead of `x`, `y`, `width` and `height`, also on a written page of another paper than its paginate (STATUS B3, G3). An image is fitted to a box by a group. | `area: margins` where margins depend on the side, and `area: bleed` where bleed does (STATUS G3). |
| `\frame(shape: geometry)`, text flows inside | PARTIAL | S1: a geometry call or a declared outline's name directly in a page's body; each line takes the widest stretch inside the outline across its band, less the inset, in its column; fill and stroke follow the outline; the frame inspector's Shape (LANGUAGE "Shaped frames"). | Text on both sides of a notch (S2); a shaped frame in a group or artwork; footnotes, tables, lists, lanes, spans, the grid, drop caps and first-line styles in it; `vertical-align` other than `top` is refused with a shape (S3a, LANGUAGE "Frame alignment"); `first-baseline` other than `ascent` too (S3b); `grow` with a shape is refused (3176). |
| `\frame(along:)` and `path-side`, `path-align`, `path-effect`, `path-start`, `path-end` | PARTIAL (T1, T2a to T2e) | One line along a path in a page's tree, its groups and artworks; every `path-side`, `path-align` and `path-effect`, `path-start` and `path-end`; a caret, clicks and selection along the path; the frame inspector's Shape, Path side, Path align and Path effect (LANGUAGE "Text on a path"). | A caret on an empty path line (STATUS Text on a path); strikes, lines, links and boxes in its text, which is plain paragraphs (3122, 3135). |
| `\frame(columns, gutter)` | SAME | VALUE_MATRIX `frame columns` (1–16) and `gutter`. | |
| `\frame(column-balance)` | SAME | `column-balance: true` (VALUE_MATRIX `frame column-balance`) on the frame holding its text's last line, as for a paginate; its columns share one rounded measure. | |
| `\frame(column-rule)` | ABSENT | Column rules exist on tables only (T1). | Paint (S). |
| `\frame(inset: insets)` | PARTIAL | A single length (VALUE_MATRIX `frame inset`). | Per-edge record. |
| `\frame(vertical-align: top\|center\|bottom\|justify)` | DONE (S3a) | Moves a rectangular frame's composed lines in its box after composition (pagination), `center` and `bottom` all its columns by their least room, `justify` each column's lines spread to its foot; the frame inspector's Vertical align (LANGUAGE "Frame alignment", VALUE_MATRIX `frame vertical-align`, problem 3165). | Other than `top` refused with a shape, beside a wrap, on the baseline grid, with an object at a column's top or bottom or a span, and `justify` with a table, lanes or a drop cap. |
| `\frame(first-baseline)` | DONE (S3b) | `ascent` is the rule that held (a line's own height above its baseline); `cap-height` and `x-height` (OS/2, of the face the paragraph starts with), `leading` and a length place each column's first baseline in composition, the optimizer, balancing and pagination by one hook beside the grid's; the frame inspector's First baseline (LANGUAGE "Frame alignment", VALUE_MATRIX `frame first-baseline`, problem 3166). | Refused with a shape, in a story a wrap reaches and with objects at a column's top or bottom; a table's, a split paragraph's and an object's lines keep their own place. |
| Auto-size: omitted `height` or `width` fits; `grow: up\|down` | PARTIAL (G3e) | An omitted `height` on a rectangular frame holding its own text or ending its route is derived from its text each time it composes, never written; `grow: up` keeps `y` as its bottom edge; grown past the bleed warns (4006); the frame inspector shows its Height read-only (LANGUAGE "Auto-size frames", STATUS "Frame alignment and growth"). **Fit frame to text** remains the one-shot planner that writes `height`. | An omitted `width`, more than one column and `column-balance` with auto-size are refused (3176), as are a wrap reaching the frame and an object at its column's bottom. |
| `\frame(wrap-ignore)` | SAME | `wrap-ignore: true` lets every wrap pass the frame's text (LANGUAGE "Text wrap"). | |
| `\frame(fill, stroke, corner)` | SAME | A frame's `fill:`, `stroke:` (a box's line, or a record of its edges) and `corner:`, painted in its box behind its text and never passed to it, also in an artwork; the frame inspector writes each (AUTHORING "A frame's own paint"). | Object styles have a row of their own. |
| `\frame(style)`, object style | DONE (G2b) | Its fill, stroke, corner, inset, columns and gutter from its style or `for: \frame` styles; it never passes text properties to its text (LANGUAGE "Named styles"). | `vertical-align`, `first-baseline`, column rules (S3). |
| `\frame(…){text}`, a frame with its own text | DONE (B3d) | `\frame(id, …){text}` holds its own text: on a page a story of its own, typed into in place, and in an artwork text repeated read-only (AUTHORING "Reusable compositions"; STATUS B3). | Auto-size is the row above; an empty frame is a refusal until there are warnings (section 1). |
| `\image("file")` | SAME | The subject locates a project PNG, JPEG, TIFF, PDF or SVG; images naming one path share its bytes, and a missing file refuses at the image (LANGUAGE "Image files"). | |
| `\image(sha256)` | SAME | `sha256:` pins the file's bytes. | |
| `\image` of JPEG | DONE | Baseline and progressive Huffman, 8-bit grey, YCbCr, RGB, CMYK and YCCK, by an in-tree decoder; PDF embeds the exact bytes through EOI (DCTDecode); an sRGB ICC profile (by its colorimetry) is DeviceRGB, another usable profile `/ICCBased`; EXIF orientation is applied by an exact matrix in PDF and SVG; resolution from JFIF, else EXIF, else XMP; an unusable profile (3093) or another coding (3092) refuses at the image (LIVE_PUBLISHING "Immutable image paint"). | |
| `\image` of PDF | DONE | One page placed whole: a bounded reader in core (classic and compressed cross-references, object streams, Flate with PNG predictors by its own inflater), PDF output a form XObject with the page's box, rotation, resources and content copied and renumbered; the preview draws the page's box with its file and page and the notice "placed PDF pages paint in PDF output only". Encryption, damage, filters, annotations, optional content, unembedded fonts, a page past the document and what the reader does not read refuse at the image (problems 3097 to 3106; LIVE_PUBLISHING "Immutable image paint"). | |
| `\image` of SVG | DONE | A closed subset read into native paint by a bounded reader in core, alike on screen and in the PDF: shapes, groups, fills and strokes with gradients, opacity, fill rules, caps, joins, miter limits, dashes, transforms, `viewBox`, `preserveAspectRatio` and one-shape clip paths. Scripts, outside references, embedded content, filters, masks, style sheets, animation, text and what is not drawn refuse at the image (problems 3108 to 3118; LIVE_PUBLISHING "Immutable image paint"). | |
| `\image(pdf-page, pdf-box)` | DONE | `pdf-page:` a whole number from 1, `pdf-box:` `crop` (default), `art`, `trim`, `bleed` or `media`, each within the media box; on a PNG, JPEG or TIFF either refuses (3106). | |
| Natural size from the file (stored ppi, 72 if none); one of `width` or `height` scales | SAME | An image is its PNG's, JPEG's or TIFF's pixels at their stored resolution, exactly, or 72 ppi, and a PDF page its box as shown (the crop box unless `pdf-box:` names another) in points, read when the graph locates the file; one of `width` or `height` scales it in the natural aspect, and both refuse at the second (AUTHORING "Images: file, natural size, fitting and cropping"). | |
| `\image(alt)` | PARTIAL (G6b) | A bare `\image` as a figure's picture, or anchored in text on its own lines, at a column's top or bottom or in a margin, takes `alt:`: a `Figure` with it, decoration with none or an empty one (LIVE_PUBLISHING "Tagged PDF profile"). A page-tree `\image` takes no alt and is always decoration. | One in its line (its paragraph's content); a page-tree image, which has no place in reading order (S). |
| `\image` of TIFF | DONE (G10 I10, gate pending) | A baseline TIFF's first image by a bounded reader in core: grey, RGB and CMYK at 8 or 16 bits, alpha straight or premultiplied, strips or tiles, chunky or planar, uncompressed, LZW, Deflate or PackBits with or without a predictor, either byte order; resolution, EXIF orientation and an ICC profile from IFD0. PDF writes its samples at their depth (DeviceGray, DeviceRGB, DeviceCMYK or `/ICCBased`, a soft mask for alpha); the preview and SVG show the engine's PNG of it. JPEG data (3221), another compression (3222) and another form (3223) refuse at the image (LIVE_PUBLISHING "Immutable image paint"). | |
| `\image` of PSD or AI | ABSENT | PNG, JPEG, TIFF, PDF and SVG only. | Refused, naming the formats admitted (STATUS Placement). PSD and AI are deferred by the maintainer: [ROADMAP](ROADMAP.md) F19. |
| `\image(anchor)` and wrap options | PARTIAL (W1, W2) | `wrap`, `wrap-gap` and `wrap-side` on an image in a page's tree, its groups and artworks, and on decorations (W1, W2; LANGUAGE "Text wrap"). | `anchor` on an image, and a wrap on an object in text. |
| `wrap: outline` following alpha or the vector outline | PARTIAL | A drawn shape's outline, a PNG's or JPEG's picture (a transparent PNG's by its alpha: each row's visible span, traced when the file is decoded, G6d gate pending), or a group's of these, in a page's tree under no clip or mask, across each line's band (W3, LANGUAGE "Text wrap"). | A PDF's or SVG's drawing, a line, a use, a decoration, under a clip or mask, inside an artwork (3158). |
| `\rectangle(x, y, width, height, fill)` | SAME | `\rectangle(x:, y:, width:, height:` or `area:`, `fill:)`, with no id (AUTHORING "Drawn shapes"). | |
| `\rectangle(stroke, corner, overprint, style)` | PARTIAL | `stroke:` is a line: a paint, a `\let` line's name, or a record of `paint`, `width`, `dash`, `cap`, `join` and `align`, painted over the fill (beneath it aligned outside); the shape inspector writes each part, and its Stroke gives or removes a whole stroke by a paint's name, and Duplicate copies its own bytes with every option (G43c, gate pending); `stroke:` may also be a record of its edges, each a line, drawn in runs of alike edges and edited edge by edge in the inspector; `corner:` rounds it, drawn or as an outline, and the inspector writes one radius; `overprint:`, written by the inspector too (AUTHORING "Drawn shapes", "Colours"); `wrap`, `wrap-gap`, `wrap-side` directly in a page's body, Wrap and Wrap gap in the inspector (LANGUAGE "Text wrap"). | `style` and `anchor`; a gradient stroke. `style` is built (G2b): an object style gives its fill, stroke, corner and overprint. |
| `\ellipse(…)` | PARTIAL | `\ellipse(x:, y:, width:, height:` or `area:`, `fill:, stroke:, overprint:)` draws the inscribed ellipse, its whole stroke given or removed by the shape inspector's Stroke (G43c, gate pending); as a value, `\ellipse(width:, height:)`, an outline (AUTHORING "Drawn shapes", "Geometry values and clipping"); wrapped as a rectangle is, by its box. | `anchor` and `style`; `wrap: outline` (W3). `style` is built (G2b): an object style gives its fill, stroke, corner and overprint. |
| `\line(x, y, to: point, stroke)` | PARTIAL | `\line(x:, y:, to: (x:, y:), stroke:)`, the built-in black and 1pt unless written; `overprint:` none or stroke; `stroke` a line of every part but `align`, with arrowheads `start` and `end` (`arrow`, `triangle`, `circle`, `bar`) (AUTHORING "Drawn shapes"). | `style`. `style` is built (G2b): an object style gives its fill, stroke, corner and overprint. |
| `\path(x, y, fill, stroke){segments}` | PARTIAL | `\path(x:, y:, fill:, stroke:){…}` draws its segments' outlines, open or closed, with their origin at `x`, `y`, non-zero filled; no id; as a value, an outline, its `x` and `y` added to its points exactly; its stroke a line, with arrowheads on open ends and alignment on closed outlines, and `overprint:` (AUTHORING "Drawn shapes", "Geometry values and clipping"). | `anchor`, wrap and `style`. `style` is built (G2b): an object style gives its fill, stroke, corner and overprint. |
| `\move`, `\to(x, y, via)`, `\close` | SAME | `\move(x:, y:)`, `\to(x:, y:)`, `\to(x:, y:, via: (x:, y:))`, the quadratic that passes through `via` halfway, and `\close`, only in a `\path` body; the first outline starts at the origin (AUTHORING "Drawn shapes"). | |
| `\union`, `\intersect`, `\subtract` | PARTIAL | `\union(x:, y:, fill:, stroke:, layer:, overprint:){…}` and the others draw the boolean of at least two outlines, geometry calls or declared outlines written as commands; as a value, `\union{…}`, an outline; `\subtract` removes the later ones from the first; non-zero fill; at most 16 operands, depth 8 (AUTHORING "Geometry values and clipping"). | `anchor`, wrap and `style`, as on `\path`. `style` is built (G2b): an object style gives its fill, stroke, corner and overprint. |
| Geometry named and drawn: `\let(lens: …)`, `\lens(x:, fill:)` | PARTIAL | `\let(lens: \intersect{…})` names an outline; `\lens(x:, y:, fill:, stroke:, layer:)` draws it, and `\lens(x:, y:)` joins a boolean; paint in an outline refuses (problem 3016); Layers lists a drawn one by its name, renames it with its uses and clips, and converts a boolean to a `\path` (AUTHORING "Drawn shapes", "Geometry values and clipping"). | A library's outlines are not imported by `\use`; the `geometry` input type (section 2). |
| Placing an artwork by name, `\name(x, y, …inputs){body}` | DONE (B3e-1, B3e-2) | `\name(x:, y:, …inputs){body}` in a page, group or artwork; a use has no id and is `#N` in the editor (STATUS B3). | Inputs other than lengths are `\artwork`'s row (section 2). |
| `\group{…}` | SAME | `\group{…}` in page-tree bodies has no id (`id:` is an unknown option); a neutral group is the identity; the editor's Group writes one, and Layers lists it as `Group #N` (AUTHORING "The page tree"). | |
| `\group(x, y)` | DONE (R3a) | `\group(x:, y:)` in the parent's coordinates (AUTHORING "Visual composition"). | |
| `\group(rotation: angle)` | DONE (R3a) | `rotation:` in degrees, counter-clockwise, −360 to 360 (VALUE_MATRIX `group rotation`). | `deg` is a unit of plain numbers (section 1). |
| `\group(scale)` | SAME | A Ratio or an `(x:, y:)` record, 1% to 10000%. | |
| `\group(skew)` | DONE (G4d) | `skew:` one Angle, x's alone (the horizontal shear), or an `(x:, y:)` record of Angles, each below 90deg in magnitude (AUTHORING "Coordinates"); Layers' Skew writes `skew: <n>deg`. | |
| `\group(origin)` | SAME | An `(x:, y:)` record. | |
| `\group(matrix: [a, b, c, d, e, f])` | DONE (R3a) | `matrix: [a, b, c, d, e, f]`, y-down (AUTHORING "Coordinates"). | |
| `\group(clip: geometry)` | PARTIAL | `bounds`, the group's box; `outline` (G42f), its children's combined outline, one child's exactly, more their union on the boolean grid, a line adding nothing (problem 3186; AUTHORING "Clip"); a geometry call, `clip: \ellipse(…)`; or a `\let` outline's name, in the group's coordinates after fitting (VALUE_MATRIX `group clip`); Layers' Clip offers `outline` on any group. A record is no geometry. | `outline` around a use of an artwork, text, or a group with its own clip is refused (3186); a figure picture's clip takes `bounds` only. |
| `\group(mask: artwork)` | SAME | `mask: art`, an alpha mask (AUTHORING "Masks"). | Inline masks: the AUTHORING table says `mask: {...}`, VALUE_MATRIX lists Symbol only. Unsure. |
| `\group(opacity)` | SAME | VALUE_MATRIX `group opacity`. | |
| `\group(blend)` | DONE | The sixteen modes PDF and CSS share, by name: SVG `mix-blend-mode`, PDF a transparency group with `/BM` on an RGB page group with white paper; a clipped group isolates in both (AUTHORING "Processing order", problem 3095). Not yet on an anchored group in text. | |
| `\group(shadow, glow, feather)` | PARTIAL | E2: `shadow` and `glow`, a paint or a record merged by part over the defaults, drawn after the transform and before opacity and blend from one integer raster in core (coverage 4 by 4 per pixel, three box passes per axis), the same pixels in the preview, SVG and PDF; filled shapes, opaque images and groups of them; located refusals 3128 to 3133 (AUTHORING "Processing order"). E2b: `feather`, a soft mask from the same raster; every effect's pixels kept across publications. E3a: `blur: 0`, a hard shadow or glow drawn as vector. E3b: strokes, lines, arrowheads and boxes stroked by edge in the content. E3c: PNGs that can be transparent, by their alpha. E3d: any ink (CMYK, Lab, spot) for a hard shadow or glow. E4a: frames' text in the content, by its glyphs' outlines and rules, bounded and its size refused by paint. E4b: groups in artworks, decorations, spreads' art and flows' pages and inside rotated, scaled, skewed or fitted groups, each occurrence drawn in page space. E4c: CMYK, Lab and spot paint for blurred effects, the ink through a mask of the pixels. E4d: text under `blur: 0`, its glyphs' outlines copied as filled paths. E4e: figures and objects set in that text, painted inside the group before its effects and vetted as its content. E4f: groups in a mask's body (in the masked scope's coordinates) and in an artwork set in text (through the scopes around its line). | Placed PDF and SVG, masks and nested effects in the content; groups written in text; a group style. |
| `\group(arrange: row\|column\|grid, columns, rows, gap)` | SAME (G42e) | Each child in the next cell of a row, a column or a grid `columns` wide or `rows` high, columns as wide as their widest and rows as tall as their tallest child, `gap` apart, each by `content-align` (centre by default); a child's own x and y cancelled, so a drawn shape may leave them out; exact, materialized once, before fit; problem 3185 for the forms; Layers' group inspector writes Arrange, Columns, Rows and Gap, and refuses moving an arranged child (AUTHORING "Coordinates"). | A frame in an arranged group still writes x and y. |
| `\group(width, height, fit: contain\|cover\|stretch, content-align)` | SAME | A group's box and fit, before its clip and transform, exact and materialized once (AUTHORING "Coordinates"); Layers writes each field, and the image tools write an image's group. An image fitted by its group has its natural size as its bounds. | `content-align` needs `fit` or `arrange`. |
| `\group(area)` | ABSENT | `area:` exists on frames and rectangles (B3f-3). | On groups and images it needs a group box (STATUS B3). |
| `\group(alt)` | PARTIAL (R2, G6b) | `alt:` on a figure's picture group (LANGUAGE "Figures"), and on a group anchored in text on its own lines, at a column's top or bottom or in a margin: a `Figure` with it, decoration without (G6b); an artwork's use as a figure's picture takes `alt:` too. | A group in its line, a page group (S). |
| `\group(layer, style, anchor)`, wrap options on a group | PARTIAL | `anchor: above \| inline \| top \| bottom \| outside \| inside` on a sized group written in text (LANGUAGE "Anchored objects"); `layer` and `style` absent; wrap options refused where written (3120). | Sections 3 and 2; a group's wrap (W2). `style` is built (G2b): its opacity, blend, shadow, glow and feather. |
| Fixed processing order: arrange, fit, clip, mask, transform, effects, opacity, blend | SAME | Children, then their arrangement, then fit into the group's box, then clip × mask, then transform, then shadow, glow and feather, then opacity and blend (AUTHORING "Processing order"). | |
| Coordinates: origin top-left, y down, page origin at the trim | SAME | AUTHORING "Coordinates". | |
| `fill: paint` (colour, tint, gradient, `none`) | DONE (C3a, C3b, C5c, T1) | `fill:` on `\rectangle`, `\ellipse`, `\path`, the booleans and a drawn outline takes a colour, a tint, a gradient or `none` (VALUE_MATRIX `rectangle fill`), and on `\frame`, the paragraph box (VALUE_MATRIX `paragraph box fill`) and tables, rows and cells, painted as paragraph boxes are (LANGUAGE "Tables"). | |
| RGB `(r:, g:, b:)` | SAME | Same record. | |
| CMYK, grey, Lab and spot colours | SAME | `(c:, m:, y:, k:)` and `(gray:)` shares, `(l:, a:, b:)` under D50 and `(spot: "Name", fallback: CMYK)` spot inks, wherever a colour is read; a tint of a spot stays that ink; gradients in one space; DeviceCMYK, DeviceGray, /Lab and /Separation in PDF, an sRGB preview on screen (QUANTITIES "Colours", LIVE_PUBLISHING "Print colour"). A library's spot ink is the document's of that name, one fallback a name (problem 3195; G7a, gate pending). | Lua names any of them by its `\let` name (`doc.color{color = 'gold'}`, `fill = 'gold'`), printing as its ink (G7b, gate pending). |
| Built-in `black`, `white`, `paper`, `registration`; black text overprints | DONE (G3a) | `black` is K100, and text in it (by default or named) overprints its fill; `white` and `paper` are no ink; `paper` previews as `\document(paper:)` in the editor; `registration` is every ink, /Separation /All (LIVE_PUBLISHING "Print colour"). | |
| `\linear-gradient`, `\radial-gradient` | PARTIAL | Two to eight stops, evenly spaced or `(at:, color:)` records, in one colour space; a fill of a drawn shape or a box, an axial or radial shading in PDF and an SVG gradient; a whole stroke's paint on a line, a drawn shape, a frame or a column rule, spanning the box its line paints, through a shading pattern in a form of its own in PDF and the same SVG gradient (G42c; QUANTITIES "Gradients"). | On text, text lines, a box's edges, `\let` lines and the paragraph and table boxes' strokes; midpoints (LANGUAGE_12 §10, Later). |
| `\tint(color, amount)` | SAME | That share of a colour's ink in its own space; a tint of a spot stays that ink (QUANTITIES "Colours"). | |
| `overprint` | SAME | `overprint: none \| fill \| stroke \| both` on the drawn shapes (a line's none or stroke), an ExtGState with /OP, /op and /OPM 1 around that paint in PDF; the shape inspector writes it. The screen does not simulate it (LIVE_PUBLISHING "Print colour"). | |
| Line values (`paint`, `width`, `dash`, `cap`, `join`, `align`, `start`, `end`, `offset`) | PARTIAL | A drawn shape's `stroke:` and text's `underline:` take a paint, a `\let` line's name or a line record of the parts the option lists, merging by part with the default line; named lines are declared with `\let` (VALUE_MATRIX `rectangle stroke`, `text underline`; AUTHORING "Drawn shapes"). | `column-rule` outside tables; `overline` and `strike` as lines; merging with an inherited line in object styles. |
| Edge records on boxes, `stroke: (top: ink)` | PARTIAL | On a `\rectangle` drawn as itself, a `\frame`, the paragraph box and tables, rows and cells (T1): `(top:, right:, bottom:, left:)`, each a box's line merged by part with the default line, an edge not written not stroked; alike neighbouring edges drawn as one run meeting at their corners with its join, four alike exactly the whole stroke; alignment moves each edge's line half its width, rounded once; at a rounded corner each edge's line runs along the corner's arc (its radius less the line's shift), a run turning it whole and a run's end stopping at its middle on the diagonal (G44a); mixed, repeated or unknown edges are problem 3071; the frame and shape inspectors write each edge's paint and width (AUTHORING "Drawn shapes"); an edge record, and a corner record, may be named with `\let` on a drawn rectangle, a frame (G42d), the paragraph box and tables, rows and cells (G44b), read as if written in place, the inspector refusing an edge edit there as a relationship. | Edge records through object styles; a library's named record on the paragraph and table boxes. |
| `corner` radius | SAME | One length, or `(top-left:, top-right:, bottom-right:, bottom-left:)` merging by part with zero, on `\rectangle`, `\frame` and the paragraph box; each radius at most half the shorter side; quarter circles as cubics (AUTHORING "Drawn shapes"). | On tables and cells too (T1). |
| `wrap`, `wrap-gap`, `wrap-side` | PARTIAL (W1 to W3) | On every drawn shape, image, group and artwork use in a page's tree, its groups and artworks, and on decorations: `wrap: bounds \| jump \| jump-column \| outline` (a drawn shape's, an image's or a group's outline, W3 and G6d), `wrap-gap`, `wrap-side: largest \| left \| right \| both` (both since W1c; by the spine with a binding); `wrap-ignore` on a frame; footnotes, objects at a column's top or bottom, and growth passes beside a wrap (W5a, W5b, W5d, gate pending) (LANGUAGE "Text wrap"). | `wrap: <geometry>`; a wrap on an object written in text and a frame's own wrap; lists, drop caps, first lines, balance, tables, lanes, spans and the grid beside a wrap (refused, W5c); an object style's wrap (STATUS Text wrap). A PDF's or SVG's drawing has no outline yet (3158). |
| `anchor: inline\|above\|top\|bottom\|outside\|inside` | PARTIAL (A1 to A4) | `above` on `\figure`, `\table`, a `\group` (sized, or at its picture's natural size) and a bare `\image` (its file's natural size, or scaled by one length) in text; `inline` (a visual's default) on such a group or image in a paragraph; `top`, `bottom`, `outside` and `inside` on `\figure` and such a group or image (LANGUAGE "Anchored objects"); `top`, `bottom`, `outside` and `inside` on a table refused where written. | Top and bottom beside footnotes, repeated table rows, lanes, spans, the grid and balance; an artwork's bare use in text; anchors on drawn shapes and tables other than `above`; margin notes with captions; a wrap on an anchored object. |
| `span` and `align` for anchored objects | DONE (A4) | `span: all \| n` on `\figure` (its caption with it) and on a sized `\group` on its own lines, with `align` within the spanned width (A4, LANGUAGE "Anchored objects"); refused on an object in its line or a margin note. | `span` on a table already works (T3). |
| Margin notes (`outside` or `inside`, one gutter from the text area) | PARTIAL (A3) | `anchor: outside \| inside` makes a captionless figure or a sized `\group` a margin note beside its anchor line, one gutter from the text, moving no text (LANGUAGE "Anchored objects"). | A margin note with a caption, `align`, no line after it or no room on its page is refused. |

## 5. Text and typography

| Target property or form | Class | Current form / evidence | Notes |
| --- | --- | --- | --- |
| `font-family` | SAME | Text property (VALUE_MATRIX `text font-family`). | |
| `font-size`, with `em` against the parent | SAME | VALUE_MATRIX `text font-size`; TYPOGRAPHY "Font size". | |
| `font-weight: 100–900` | PARTIAL | `font-weight` 400 or 700 (VALUE_MATRIX `text font-weight`; LANGUAGE_12_TASK amendment 12). | Other weights with variable fonts (M). |
| `font-width` | ABSENT | | Fonts (M). |
| `italic: true\|false\|toggle` | PARTIAL | `italic: true \| false` (LANGUAGE "Named styles"); nested `\emph` is idempotent. | `toggle` is absent (S). |
| `color: paint` | DONE (G43b, gate pending) | Any colour value: RGB, CMYK, grey, Lab, a spot ink, a tint or a name (AUTHORING "Visual composition", Colours; C3a, C5e), or a gradient spanning the box of the frame the text stands in, in PDF, SVG and the editor; Styles' Text color takes a colour's or gradient's name (LANGUAGE "Prose and formatting", TEXT_DISPLAY "Gradient text"). | Gradient text's lines and text-stroke need their own paint (a located refusal). A library's styles and Lua's `doc.color`/`doc.format` take a gradient colour too (G44c). |
| `text-stroke` | DONE (G43a, gate pending) | `none`, a paint, a `\let` line's name or a line of `paint`, `width` (1pt) and `join`, merging by part with the inherited stroke; a paint left out is the text's colour; stroked over the fill, centred, by a page-space pen whatever the glyph's horizontal scale or turn, in PDF, SVG and the editor's canvas; `overprint: stroke \| both` overprints it; Styles' Text stroke writes it (LANGUAGE "Prose and formatting", TEXT_DISPLAY "Text strokes"). | A first line's style (3087) takes none; a shadow, glow or feather over stroked text is refused (3131). A library's styles and Lua's `doc.format{text_stroke = …}` take it as source does (LO1b, gate pending; LUA_RUNTIME). |
| `tracking`, fixed letter spacing | DONE (C4c-2) | A text property, an em length of the text's own size from -0.1em to 1em, exact, after each cluster but a word space, a tab, a drop cap's letter and its line's last; in every width line breaking measures, its own term in glyph geometry, never scaled by justification (LANGUAGE "Named styles", EDITOR_TYPOGRAPHY "Fixed tracking"). A library's styles take it (G7a, gate pending), and Lua's `doc.format{tracking = 0.05 * em}` (G7b, gate pending). | A story with tracking composes every edge exactly (no line index). |
| `baseline-shift`, `horizontal-scale`, `vertical-scale`, `slant` | ABSENT | | Shaping, paint and caret geometry (M). |
| `underline`, `overline` as lines or `true` | PARTIAL | `underline:` is `true`, `false` or a line of `paint`, `width` and `offset` (from the baseline down to its centre), merging by part with the underline it overrides; `overline` a Boolean drawn from face metrics (LANGUAGE "Prose and formatting"). | `overline` as a line. |
| `strike` as a line | PARTIAL | `\strike` draws one stroke per line from OS/2 metrics, "in black" (TEXT_DISPLAY "Strike rules"). | A `strike` property and line values are absent. |
| `overprint` on text | DONE (G42b) | `overprint: none \| fill \| stroke \| both` is a text property in the flat registry (inherited apart from the colour; a drawn shape's object style reads the same name): `fill` and `both` put any colour's glyphs under /ov, `none` and `stroke` knock out even the built-in black, unset keeps the built-in black's overprint; text lines knock out; Styles' Overprint in print writes it (LANGUAGE "Prose and formatting", LIVE_PUBLISHING "Print colour"); a library's styles and Lua's `doc.format{overprint = 'fill'}` take it too (G44c). | A first line's style takes none. |
| `language` | SAME | String or Symbol (VALUE_MATRIX `text language`). | Hyphenation for en-us and da only. |
| `math-font` | DONE (M2b) | A text property naming a declared family whose face has a MATH table, inheriting as `font-family` does (LANGUAGE "Maths"). | |
| `caps`, `figures`, `figure-spacing`, `ligatures`, `discretionary-ligatures`, `kerning`, `fractions`, `ordinals`, `swash`, `stylistic-sets`, `features` | PARTIAL (C4a) | Every one but `features` resolves to OpenType feature masks carried in the shaping key (LANGUAGE "Named styles"; STATUS C row). | `caps: all`, `kerning: optical`, `features: ["tag"]`, small-caps synthesis. A library's styles take the rest (G7a), and Lua's `doc.format` as source spells them (G7b; both gate pending). |
| Superscripts, subscripts and small capitals synthesized when the face lacks them | PARTIAL | Prose scripts synthesized (7/12 size, shifted baseline); small capitals not yet. | Small-caps synthesis (M). |
| `leading` | PARTIAL | Paragraph `leading`, an absolute Length only (VALUE_MATRIX). | `em`, as in the target default `1.4em`, is absent (S). |
| `align: start\|end\|center\|justify` | DONE (B2) | A flat composition property (VALUE_MATRIX `composition align`). | |
| `align: start-justify\|center-justify\|full-justify` | ABSENT | `justify` sets its last line at the start. | Justification (S to M). |
| `direction: ltr\|rtl` | ABSENT | Direction comes from the text; "Not supported: an explicit `dir:`" (EDITOR_TYPOGRAPHY "Writing direction"). | Decided as the target says (maintainer, 29 November 2026; [ROADMAP](ROADMAP.md#open-decisions)); pending in group G5 (audit Q16). |
| `space-before`, `space-after` | SAME | VALUE_MATRIX. `space-before` is dropped at the top of a column, frame or page except with `break-before: page` and at a paginate's opening top; no spacing crosses a column's end (LANGUAGE "Named styles"). | |
| `start-indent` | SAME | VALUE_MATRIX paragraph `start-indent`; items add to the enclosing item. | Absolute lengths only. |
| `end-indent`, `first-indent` | PARTIAL | `end-indent` narrows every line at the end edge; `first-indent` (signed) is added to the start indent of the first line alone, which takes its own measure; never before the start edge (refused where the paragraph stands); start and end follow the direction; a drop cap's paragraph takes no first indent (LANGUAGE "Indents"). | Absolute lengths only. |
| `tab-stops`, `tab-size`, `\tab` | PARTIAL | `\tab` advances to the paragraph's next stop: `tab-stops` (lengths or records `(at: 60mm \| end, align: start \| end \| center \| decimal, leader: ". ")`, a leader repeated across the gap on a grid from the line's start), then every `tab-size` (LANGUAGE "Tabs"). | Right-to-left tabs. Line composition (M). |
| `drop-cap`, `drop-cap-letters`, `drop-cap-style` | PARTIAL | A paragraph style's `drop-cap: N` (1 to 10) sets its first `drop-cap-letters` (1 to 8) letters N lines deep, sized from the faces' cap heights and the line pitch, on the Nth line's baseline at the start edge; lines 2 to N narrowed and after it, its lines never split, a shorter paragraph takes N lines; `drop-cap-style` gives the letters a style's face and colour (LANGUAGE "Drop caps"). | Right-to-left caps; the caret at the cap is its first line's height. |
| `first-line-style` | PARTIAL | A paragraph style's `first-line-style: name` sets the first line, as composition breaks it, in the named style's font, size, weight, italic, colour, OpenType features and tracking, between the paragraph's text and its inline formatting (CSS `::first-line`); first-fit at the line's measure (the thread's narrowest column, a lane's, a span's or a cell's), never at an automatic hyphen (an authored `\-` may end it); with a drop cap, the cap keeps its own style; Edit style's **First line style** chooser (C4f). | Automatic hyphenation at the first line's end; `language`, `underline` and `overline` in the named style (problem 3087). |
| `span: all\|n`, `split`, `split-gutter` | SAME | `split: n` (2 to 16) sets a paragraph's lines in n lanes of one width side by side in its column, `split-gutter` apart (a length or em, 1 em by default), filled in order to the least height holding them, the rest past a column's end split again in the next; `span: all \| n` sets a paragraph across its frame's columns, or n of them from the start edge, in a band of its own, the columns above it balanced and the text below going on in a new band. Refused, located: unequal frames, a split span, list items, table cells (LANGUAGE "Split paragraphs", "Spanning paragraphs"; VALUE_MATRIX). | |
| `baseline-grid-align` | SAME | A Boolean on a paragraph's style: each line's baseline moves down to the next grid line, in columns, balanced columns, span bands and lanes' band tops; a drop cap's first line and the line after its cap; a table's cells keep their leading (LANGUAGE "Baseline grid"); Edit style's Align to baseline grid writes it. | InDesign's first-line-only alignment. |
| Paragraph box: `fill`, `stroke` (rules as edges), `corner`, `inset`, `box-width` | SAME | On a style (named or `for:`) and as a `\block`'s own options, never inherited; a block's box encloses its paragraphs and adjacent equal boxes share one; left and right insets narrow and move the lines and key their plans, top and bottom are space inside the box; `box-width: column \| text \| <length>` sets the box only; painted behind the text, open where it breaks across columns, frames and pages; Edit style writes each property (AUTHORING "The paragraph box"; VALUE_MATRIX `paragraph box`). | A boxed block inside a boxed block; a library style's box; the editor writing a `\block`'s own box options; record merging across cascade levels. |
| `keep-with-next: <lines>` | PARTIAL | A Boolean (VALUE_MATRIX). | A line count (S). |
| `keep-together` | ABSENT | | Pagination (S). |
| `widows`, `orphans` | SAME | 0–8 (VALUE_MATRIX). | Defaults should be checked against the target's 2. |
| `break-before: column\|frame\|page` | SAME | VALUE_MATRIX. | `left` and `right` are in section 3 (G3b). |
| `hyphenate: Boolean`, default on | PARTIAL (B2) | `hyphenate: true \| false`, a flat composition property (VALUE_MATRIX `composition hyphenate`). | Its default is false (EDITOR_TYPOGRAPHY "Settings and defaults"); the target's true is decided, where the text's language has patterns, with a warning where it has none (maintainer, 29 November 2026; [ROADMAP](ROADMAP.md#open-decisions)), pending in the G5/G6 rebaseline commit. |
| `hyphenate-min-word`, `-before`, `-after`, `-limit`, `-capitalized`, `-zone` | ABSENT | "Providers own word rules, case policy and minima" (TYPOGRAPHY "Automatic hyphenation"). | Hyphenation provider, plus a hyphen limit in the optimizer (M). |
| `composer: paragraph\|line` | DONE (B2) | A flat composition property, default paragraph (VALUE_MATRIX `composition composer`). | |
| `word-spacing: (min, desired, max)` | DONE (C4c-1, C4c-3) | Whole percents, each 50–200%, min ≤ desired ≤ max, default 80%/100%/133% (C4c-1b); parts merge by name; every line takes the desired value, min and max inert unless justified (EDITOR_TYPOGRAPHY). | |
| `letter-spacing: (min, desired, max)` | DONE (C4c-1, C4c-3) | Signed share of the face's own U+0020 advance, each -5–5%, min ≤ desired ≤ max, off by default; desired on every line, residual after glyph scaling (EDITOR_TYPOGRAPHY). | Latin left-to-right only. |
| `glyph-scaling: (min, desired, max)` | PARTIAL (C4c-1) | Each 98–102% to 0.0001%, min ≤ desired ≤ max, off by default (EDITOR_TYPOGRAPHY). | `desired` only at 100%, refused otherwise: desired glyph scaling scales every glyph of every line and is not built. |
| `protrusion: Boolean` | DONE (B2, R11) | `protrusion: true \| false`, as `hyphenate` (EDITOR_TYPOGRAPHY "Optical fitting"). | |
| `marker`, `marker-gap` | DONE (G2d) | `marker:` a string replacing a bulleted item's bullet, `marker-gap:` an absolute length from the marker to the text (6pt unless set), on a list, an item, their styles or `for: \list` styles (LANGUAGE "Lists"). | The 0.5em default and `em` gaps wait for a rebaseline; an item in lanes stays refused. |
| `\emph`, `\strong` | SAME | LANGUAGE "Prose and formatting". | |
| `\strike` | SAME | | |
| `\underline` | DONE (B2) | A formatting command over the `underline` property (STATUS B2). | |
| `\color(value)` | DONE (B2) | A formatting command taking any colour value (STATUS B2; C3a). | |
| `\format(style, …properties){…}` | DONE (B1) | `\format(name, …){…}`, the style its subject (LANGUAGE "Inline and paragraph scope"). | |
| `\block(style, …properties){…}` | DONE (B1, B3b-4, G2a) | `\block(name, …){…}`: the style as its subject; every paragraph property (indents included), composition property and the paragraph box as its own options, before its style's; headings, lists and other blocks in its body (LANGUAGE "Inline and paragraph scope"). | |
| `\space`, an ordinary space | SAME | `\space`, one U+0020 (WHITESPACE "Implemented explicit space"). | |
| `\space(thin\|hair\|em\|en\|figure)` | DONE (B2) | `\space(kind)` (STATUS B2). | |
| Ordinary spaces beside `\space`, `\tab`, `\newline` merge into them | DONE (C4b, G2a) | Spaces on either side of a `\tab` or a `\space(kind)` merge into it, and a `\newline` takes those beside it (WHITESPACE). The plain `\space` is itself an ordinary space written explicitly and takes none. | |
| `\newline` | SAME | `\newline`. | |
| `\nobreak{…}` | DONE (B2) | `\nobreak{…}` (STATUS B2); `doc.nobreak` in Lua (G7b, gate pending). | |
| `\verb{…}`, inline literal text | DONE (A4, B2) | `\verb{…}` or `\verb[[…]]`: every space kept, appearance from `for: \verb` styles (LANGUAGE "Literal text"). | |
| `\verbatim{…}`, a literal block | DONE (A4, B2, R13, G1b) | `\verbatim{…}` or `\verbatim[[…]]`: keeps its spaces, line endings and blank lines exactly, never justified or hyphenated, anywhere in a paragraph's text, appearance from `for: \verbatim` styles or its own `style:` (LANGUAGE "Literal text"). Since G1b the indentation its lines share and its closer's own line are not shown (LANGUAGE_12 §12, "Verbatim"). | No monospaced font is bundled (STATUS "Language limits"). |
| Typed Unicode spaces are kept | SAME | Bytes are preserved; unsure about display widths. | |

## 6. Structure, numbering and references

| Target form | Class | Current form / evidence | Notes |
| --- | --- | --- | --- |
| `\heading(id){…}` | SAME | The id is the subject, a Symbol (LANGUAGE "Native headings"). | |
| `\heading(level)`, default 1 | DONE (B2) | `level:` an exact integer 1–6, default 1 (LANGUAGE "Native headings"). | |
| `\heading(contents: false)` | DONE (B2) | Leaves the heading out of `\contents` (LANGUAGE "Numbering, logical order and the outline"; task amendment 13). | |
| `\heading(start)` | DONE (C2b) | `start:` sets the counter at the heading (LANGUAGE "Native headings"). | |
| `\heading(style)` | DONE (B2) | An element's own `style:`, before every `for:` style (LANGUAGE "Named styles"). | |
| `\quote{…}` | DONE (B2) | A block tagged `BlockQuote`, styled by `for: \quote` (STATUS B2). | |
| `\list(kind: bulleted\|numbered)` | DONE (B2) | `\list(kind: bulleted \| numbered)` (LANGUAGE "Lists"). | |
| `\list(start)` | SAME | `start:`, a whole number. | |
| `\list(style)`; `level` identifying for `for:` | DONE (B2, G2a) | `for: \list(kind:, level:)` selects lists by kind and level; `\list(style:)` and `\item(style:)` and their own property options come first, an item's before its list's, and a list's style numbers its items; Styles → Apply to heading or list at source caret writes `style:` (LANGUAGE "Lists", "Named styles"). | Lua-made lists and items take no `style` (Q24). |
| `\item{blocks}` | SAME | LANGUAGE "Lists". | |
| `\link(to)`, with an id or a URL as the subject | SAME | `\link(intro)`, `\link("https://…")`: the target is the subject (LANGUAGE "Links and references"). | |
| Any element with an id is a target | PARTIAL | Headings, figures, tables and equations are `\ref` targets; a page reference's are headings and figures (LANGUAGE "Links and references", "Tables", "Maths"). | Frames, stories and pages, as a page reference's target too ("continued on page 34") (STATUS C6). |
| `\ref(to)` with `show: label\|number\|title` | SAME | `\ref(target, show: label\|number\|title)`, the target the subject: the formatted label by default ("Figure 2.1"), else the title; `number` the label without its format's text (LANGUAGE "Links and references"). | |
| `\ref(show: page)` | SAME | The label of the page its target's first line was set on; composition repeats until every page reference reads its target's page, at most four times, else an error at the first unsettled one (LANGUAGE "Page references"). Targets are headings and figures. | A frame's page ("continued on page 34") (S). |
| `\ref(\heading(level: 1), show: title)`, `which`, `from` (running heads) | PARTIAL | In repeated text (decorations and artwork uses), read where each heading's first line was set after layout; `which: first\|last`, `from:` a paginate or story (LANGUAGE "Links and references"). Refused, located, in body text. | In a text owner's own text: deferred by the maintainer ([ROADMAP](ROADMAP.md) F6). |
| `\figure(id, kind, anchor, span, align, style)` + `\caption` | PARTIAL | `\figure(id, numbering:, start:, anchor:, align:, span:){picture and \caption}`, `anchor` above, top, bottom, outside or inside (LANGUAGE "Figures", "Anchored objects"). | `kind` and `style`; `anchor: inline`; a margin note's caption (S to M). |
| `\figure` body: one visual or one block, with a caption above or below | PARTIAL | The body holds one picture, `\group(width:, height:, alt:, fit:, content-align:, clip: bounds){\image("file")}` or `\group(width:, height:, alt:){\artwork-name}`, a bare `\image("file", alt:)` (its natural size, or scaled by one length) or an artwork's use `\name(alt:)` (its natural size) written directly (G6b), and at most one `\caption`, above or below as written and read in that order in tagged PDF, on their own lines or on one line (G1c: a space between the parts is layout whitespace, as a line break is); the group's `width` and `height` may be left out for the picture's natural size (G6a). | A block body (`\verbatim`, a short frame) and other `\group` options (M). |
| `\figure(kind)`, each kind with its own counter | DONE (G2c) | `kind:` a name, `figure` by default; each kind counts apart, labelled `Figure {n}`, `Listing {n}` or its name capitalised; `for: \figure(kind: plate)` selects it (LANGUAGE "Numbering, logical order and the outline"). | |
| `\caption` | SAME | Kept with its figure or table, above or below as written; uses the `caption` style; a table's takes `Table {n}.` (T1). | |
| `\contents(of, depth, page-numbers, entry-style, style)` | PARTIAL | `\contents(\heading, depth: N, page-numbers: true, style:)` lists heading titles and numbers, each with its page after a tab, settled, a `for: \contents` style's stop setting where and with what leader (LANGUAGE "Numbering"); `\contents(\table)` lists the tables by number and caption, with their pages (T4; Outline → List of tables). | Lists of figures (S), entry styles (S). Lists of figures are built (G2c): `\contents(\figure(kind: plate))`, with their pages; Outline → List of figures. |
| Counters: `numbering` as a style or a format string | PARTIAL (C2a, C2b) | `numbering:` on headings, figures, lists, notes, tables, pages and paginates is a style (`arabic`, `roman`, `upper-roman`, `alpha`, `upper-alpha`, `symbols`, `none`) or a format with `{n}`, `{1}`…`{6}` and `{p}`, from the element, its style or a `for:` style (LANGUAGE "Numbering, logical order and the outline"). | The `{tab}` placeholder is pending (LANGUAGE "Numbering, logical order and the outline"). |
| `number-style`, `reset-at`, `start` | PARTIAL (C2b, G2c) | `start:` on headings, figures, lists, tables, notes, pages and paginates; `reset-at:` `\heading(level: k)` or `none` in a counter's style (G2c) (LANGUAGE "Numbering, logical order and the outline"). | `number-style` and `reset-at: page` are pending (STATUS G2c). |
| `\page-number` | SAME | The page it is painted on in repeated text; in a text owner's own text the page its line was set on, settled (LANGUAGE "Numbering"). | |
| `\page-count` | SAME | The last page's label, in any text; settled in a text owner's own text (LANGUAGE "Numbering"). | |
| `\let` string or number shown as text, `\edition` | DONE (G1d) | A `\let` string or number written as a command in text, `\edition` or `\edition{}`, is shown as that text, generated and read-only; with options or a body, or for a value of another kind, it is refused where written (example `shared-values`, EDITOR_QUICKSTART "Shared values walkthrough"). | |
| Page references settle in at most 4 passes, else an error | SAME | The first pass reads `1` for every page reference, never an earlier publication's values; sizing and production read one table per pass; a retained story is reused only where each page it read still holds (LANGUAGE "Page references"). | Body-text fields and contents page numbers use the same loop (M). |
| Reading order for numbering and tags | DONE (B3b) | Page order, with `reading-order:` moving the stories it lists to the front; numbering and tags follow it (LANGUAGE "Numbering, logical order and the outline"; LIVE_PUBLISHING "Tagged PDF profile"). | |

## 7. Tables

| Target form | Class | Current form / evidence | Notes |
| --- | --- | --- | --- |
| `\table(id, column-widths, width, header-rows, footer-rows, …){rows, caption}` | DONE (T1, T2, T4) | T1: a block of its story's text holding `\row`s and one `\caption`; cells are story paragraphs side by side, composed at their cells' widths, typed into in place; a table breaks between rows across columns, frames and pages, its header and footer rows repeated (T2) (LANGUAGE "Tables", AUTHORING "Tables"). | Tagged as `Table` (T4). Anchors and turned cells are the rows below. |
| `column-widths` with lengths, % and `fr` | SAME | One a column: lengths, percentages of the table's width (rounded once), `fr` shares of the rest (T1). | |
| Header and footer rows repeat after every break | SAME | `header-rows` and `footer-rows` repeat at the top and foot of every part as generated, read-only paint (text, boxes, strokes): a click there takes no caret; layout leaves their room, checked apart by placement; repeated rows leaving a column no room are refused (problem 3089) (T2). | |
| `cell-inset`, `fill`, `stroke`, `corner`, `alternate-fill`, `row-rule`, `column-rule`, `header-style` | SAME | Painted as paragraph boxes are; strokes by edge (T1); `alternate-fill` the second, fourth and so on of the body rows, counted across breaks, under each row's own fill (T3, `native_table_alternate`). | |
| `span`, `align`, `anchor`, `style` on tables | PARTIAL | `align` places a narrower table in its column; `style` gives the cells text and the table its box (T1); `span: all \| n` sets the table and its caption in a span band, its columns at the band's measure, breaking on into the next frame still spanning (T3, `native_table_spanning`). | `anchor` refuses where written; a table is always `above`, in its text's flow; a partial span stands from the first column in right-to-left text too. |
| `\row(fill, stroke, min-height, style){a \| b}` | SAME | Cells side by side from the row's top, the row its deepest cell or `min-height`; its style gives cells text and paragraph properties and the row its box (T1). | |
| `\cell(span, row-span, fill, stroke, corner, inset, vertical-align, rotation, style){blocks}` | DONE | Its body holds paragraphs and lists; an empty one offers a caret (T1); `row-span` stands beside the rows it spans, which keep together and break as one, the last at least its depth (T3, `native_table_row_span`, `table_row_span_plans`); `rotation` 0, 90, 180 or 270 degrees: glyphs turned with the cell's lines' block, a quarter turn as deep as the widest of its lines set unbroken, which sets its row's depth (T6c), plain text, a turned caret (T2a), edited in place or by Edit → Turn table cell… (T5a, `native_table_turned`, `native_table_quarter`, `table_turn_editing`, `turned_cell_breaks`, problem 3155). | A turned cell carries links, their PDF boxes turned (T6d), and a quarter-turned one spans rows (T6d); a quarter turn refuses at its text with a footnote, in a spanning table or beside an object at a column's edge; a turned cell holds no strike, line, list or picture; a click on turned text says nothing yet (no Reveal source answer). |
| Rows never split; a table breaks between rows across columns, frames and pages | SAME | Each row is a keep group: a row that does not fit moves to the next column, frame or page; header rows keep with the first body row, the last body row with the footer rows; each part is painted as a table; a row taller than a column is overset (T2, `native_table_breaks` against a first-fit oracle). | |
| Table caption with its own "Table {n}" counter | SAME | Tables count apart, `Table {n}` with `numbering:` and `start:`; the caption takes the label, `\ref` writes it (T1). | `for: \table` numbering styles. |
| Table structure tags | DONE (T4) | `Table` holding its `Caption`, `THead`, `TBody` and `TFoot`, `TR`, `TH` with `/Scope /Column` and `TD` with `/RowSpan` and `/ColSpan`; repeated rows stay artifacts (LIVE_PUBLISHING "Tagged PDF profile"; STATUS C row, T4). | |

## 8. Notes

| Target form | Class | Current form / evidence | Notes |
| --- | --- | --- | --- |
| `\footnote{…}` at the column bottom, splitting across columns | PARTIAL | Set at the foot of the column holding its mark, at the thread's narrowest measure; a note that does not fit carries to the next column's foot, first there; a carry past a paginate's last page adds pages; edited where set; Edit → Insert footnote (LANGUAGE "Notes", STATUS N2). | In balanced columns the balanced height holds each column's text and notes. A table row's notes go to the area of the column holding the row (a cell spanning rows: with those rows' notes as one; a spanning table: under its band), a split paragraph's part's to its column's, a spanning paragraph's to the first column under its band. Refused, located (problem 3090), with a drop cap, break, table, lanes or span in a note's text. |
| Footnote area as one box: `stroke: (top:)`, `box-width`, `space-before` from `for: \footnote` | PARTIAL | `space-before` is the gap above each column's area; the area is one paragraph box from the `for: \footnote` style (`stroke`, `box-width`, `fill`, `inset`), drawn over every area, a carried note's too (LANGUAGE "Notes"). | The separator's width is the stroke's; no automatic rule without a stroke; the default short thin rule is decided (maintainer, 29 November 2026; [ROADMAP](ROADMAP.md#open-decisions)), pending in the G5/G6 rebaseline commit. |
| Footnote counter `reset-at: page`, `numbering: symbols`, `mark-style` | PARTIAL | `numbering:` (every style, `symbols` included) and `start:` on a note, its style or a `for:` style; restarts at the headings a format reads; `mark-style:` names a declared style for the mark (LANGUAGE "Notes"). | `reset-at` pending with every counter's (C2b); marks are not raised until superscripts are laid out. |
| `\endnote{…}` collected at `\endnotes` | PARTIAL | `\endnotes` sets the endnotes of its own text written before it, each body after its label, edited in place; an endnote nothing collects is problem 2004 (LANGUAGE "Notes"). | Collecting another text's endnotes; an empty note is refused until its text is typed. |

## 9. Maths

| Target form | Class | Current form / evidence | Notes |
| --- | --- | --- | --- |
| Inline `\( … \)` | DONE (M2, M2d) | LANGUAGE "Maths": one object of its line, its height and depth growing it; an atom on the page, edited in Source; Edit → Insert inline maths. | Breaks across lines where TeX breaks it (M2d). Not in prose scripts (refused, located). |
| `\equation(id, style){…}`, numbered at the right; `\\` lines and `&` alignment | DONE (M2) | A paragraph of its own, centred in display style; `numbering` (default none), label `"({n})"`, `\ref`; Edit → Insert equation. | Lua generates both forms, `doc.math` and `doc.equation` (G7b, gate pending). |
| Closed TeX subset: `\frac`, `\sqrt`, `\binom`, large operators with limits, Greek, `\text`, `\operatorname`, `\mathrm`, `\mathbf`, accents, `\left` and `\right`, `pmatrix`, `bmatrix` | DONE (M2) | `math_parse.c` (located refusals 3150 to 3152) and `math_layout.c` (TeX's rules on the OpenType MATH table). | `\hat` and `\tilde` stretch over a wide base by the face's variants and scripts take the face's MATH kerns (M2c). |
| `math-font` and a bundled maths font | DONE (M2, M2b) | STIX Two Math 2.13 is vendored (`tests/fonts/stix-two-math`, pinned sha256) and added by hosts to a document holding maths; `math-font` names another declared face (LANGUAGE "Maths"). | The AMS symbols (amssymb) beyond M2's closed TeX subset are on hold ([ROADMAP](ROADMAP.md) F20). |

## 10. Lua and libraries

| Target form | Class | Current form / evidence | Notes |
| --- | --- | --- | --- |
| Lua 5.1 | SAME | LuaJIT natively, PUC 5.1.5 in Wasm, with one admission subset (LUA_RUNTIME "Runtime and language contract"). | |
| A `\command(…){Lua}` body, read with Lua's own rules | DONE (B1) | The body of `\command`, like that of `\lua`, is Lua, read with Lua's own rules (GRAMMAR "Commands and attachment"; COMMANDS "Declarations"). | |
| One-expression code returns it | SAME | A body that is one Lua expression returns it: the chunk is first tried as `return` plus the body (COMMANDS "Bodies and helpers"; `test_document_evaluate` `declared_commands`, `\command(level-of, …){ doc.show(level) }`). | |
| Inputs as local variables, hyphens as underscores; `body` | DONE (B1) | Input names become Lua locals (at most 128) and the body is `body` (COMMANDS "Declarations"; task amendment 5). | |
| Units as constants, `3 * mm` | DONE (B1) | Lengths and percentages are exact objects and the units are six constants (LUA_RUNTIME; task amendments 8 to 10). | |
| A plain Lua number combined with a quantity becomes the nearest 9-digit decimal | DONE (B1) | A number meeting a length becomes the nearest nine-digit decimal (STATUS B1; LUA_RUNTIME). | |
| `doc.<command>` constructor for every built-in | PARTIAL | `doc.commands.{heading, list, item, link, ref, figure, caption, table, row, cell, block, style, strong, emph, …}`: 17 Content constructors and `doc.fr(n)` (CONTENT_VALUES "Generated native vocabulary"). | `doc.strong{ a, b }` takes its list as its body, and `doc.underline` and `doc.color` are `\underline` and `\color` (G7b, gate pending; LUA_RUNTIME). `doc.nobreak` is `\nobreak`; `doc.list` takes `numbering` as `\list` does (a format of `{n}` and `{p}`, the enclosing item's label). `doc.verb` and `doc.verbatim` are `\verb` and `\verbatim`, their text a string. `doc.space(kind)` and `doc.newline()` are `\space` and `\newline`. `doc.format` and `doc.color` take every text property, OpenType words and sets and `tracking` included, and a colour by name. `doc.math(s)` and `doc.equation{s, …}` are `\( s \)` and `\equation`, numbered and referenced with authored equations. Pending: visual and note constructors. `doc.table`, `doc.row` and `doc.cell` (T5b) take every option of their source forms, cells as a row's values and `doc.fr(n)` shares (task amendment 15), and equal the same table in source (`test_generated_tables`); a paint is an RGB record (as `doc.format`'s `color`) or a name; CMYK, Lab, spot colours and tints are named with `\let`. |
| `doc.text`, `doc.forward` | SAME | CONTENT_VALUES; FORWARD_EDITING. | |
| `doc.show` | DONE (B1) | `doc.show(value[, unit])` is a value as a string (LUA_RUNTIME "Admitted subset and showing values"; task amendment 9). | |
| A returned Lua string is plain text, never markup | SAME | LANGUAGE "Commands and explicit computation". | |
| `pairs` in sorted key order; pinned maths and number formatting | DONE (G7b, gate pending) | `pairs` in sorted key order (numbers, then strings by bytes), `ipairs`, and `math`'s exact functions (`floor`, `ceil`, `abs`, `sqrt`, `fmod`, `min`, `max`, `huge`, `pi`), the same in LuaJIT and PUC Lua; numbers format as `..` and `doc.show` write them (LUA_RUNTIME "Admitted subset and showing values"). | Decided by §9a: no `string`, `table` or transcendental maths, whose results differ between C libraries. |
| No file, network or clock access; limits counted in instructions and memory; a fresh environment per call | SAME | LUA_RUNTIME "Protection and finite limits"; COMMANDS "Library commands". | |
| Commands in `.litryn` libraries, `\tide.round`; no `.lua` libraries | SAME | LANGUAGE "Project-local libraries". | |
| Trust bound to a hash of all Lua bytes reached | DONE (G7f) | A per-session grant bound to the SHA-256 of every Lua body the document and its bank reach; editing a body or adding Lua asks again, prose keeps it, Lua edited back is trusted again (LUA_RUNTIME, EDITOR_QUICKSTART "Extension authority"). | |
| Untrusted documents render, with "needs trust" blocks | YES (G7f) | Before trust the page renders and runs nothing: each Lua command call is a read-only **Needs trust** block holding its source; an option whose value Lua computes stands in as one of its kind with warning 4010 at the call; export, proof and facts stay refused, also for a page composed before a later grant (LUA_RUNTIME, COMMANDS; EDITOR_QUICKSTART "Extension authority", "Declared commands and source completion"). | |
| An untrusted document cannot be exported | SAME | `litryn compile` exits 2 for Lua without `--evaluate` (EDITOR_QUICKSTART). | |
| Generated output is a block whose source is shown; `doc.forward` text stays editable | SAME | Reveal source; generated text is read-only (LANGUAGE "Generated structure"). | |
| Errors located at the call | SAME | COMMANDS "Implementation and callback". | |
| Reserved `index`, `cite`, `bibliography`, `glossary` | DONE (B1) | Set aside for planned built-ins; none can be declared (COMMANDS; task amendment 5). | The constructs themselves are deferred by the maintainer ([ROADMAP](ROADMAP.md) F7). |

## 11. Output and editor-facing behaviour

| Target form | Class | Current form / evidence | Notes |
| --- | --- | --- | --- |
| PDF bookmarks from headings | DONE (G7e) | Each heading read in the tag tree is a bookmark titled with its plain text (number, maths as TeX), nested by level, going to its first line (LIVE_PUBLISHING "Tagged PDF profile"; `bookmark_evidence`). | Bookmark depth, an export setting, is not offered: every level is written. |
| Tags from structure and `alt`, in reading order | DONE (G7e) | Tagged profile: H1–H6, P (with `Continues`), Code, L and LI, BlockQuote, Figure, Table and its parts, Link, Formula with its TeX as `/Alt`, a footnote's `Note` at its mark, a `Span` for a run in another language (LIVE_PUBLISHING "Tagged PDF profile"; `note_span_evidence`). | Inline formatting is no element (PDF 1.7 has no type for it); no conformance is claimed (F8). |
| A placed PDF must embed its fonts; SVG text must use declared fonts | PARTIAL | A placed page reaching a font that is not Type 3 or Type 0 and names no font file is refused at the image (3102); SVG text is refused (3115: convert it to outlines). | Text in a placed SVG set in declared fonts. |
| Errors block export, including overset and unplaced text | SAME | Preflight blocks both proof formats for overset, unplaced and overfull stories (LIVE_PUBLISHING "Native preflight"). | |
| GUI master pages copy into pages | SAME | **Pages → Master page → Apply to this page** copies another designed page's content and own `decorations:` into the selected page once, ids made unique, a story's frame joining the end of its `through:` (page tree `page-copy`, EDITOR_APP op 77; EDITOR_QUICKSTART "Master pages, detached decorations and the mask tool"). | Nothing stays linked (G3f, gate pending). |
| GUI smart reflow of designed pages | PARTIAL | **Extend to fit** adds `\page` and `\frame` declarations and appends the frames to the story's `through:` list (STATUS B3c; AUTHORING "Source-authoring assistance"). | Reflow as text grows, rather than on request. |
| GUI crop and mask tools, Layers panel, align, fit once | SAME | Crop, Fit and Fit once write the image's group, `\group(width:, height:, fit:, content-align:, clip: bounds)`, editing it in place or wrapping the image (AUTHORING "Images: file, natural size, fitting and cropping"); Layers edits any group; the selected object's **Mask** writes `mask:` on its group, or wraps it in a new `\group(mask:)` (page tree `mask`). | Mask tool G3f, gate pending. |
| Threading tool | SAME | Frame threading planners exist (AUTHORING "Source ownership"). | Their output spelling changes. |
| Hide, isolate and lock are workspace state | SAME | AUTHORING "Layers", Workspace state. | |
| Detach a decoration copy in the editor | SAME | **Publication → Decorations → Detach a copy** copies a designed page's last decoration into the page where it painted and removes it from the list (page tree `detach`); inputs, a use's body, an artwork's own story, a declared command or decorations by page refuse (`not-copyable`). | G3f, gate pending. |

## 12. Removed current features and their replacements

| Current form (owner) | Class | Target replacement | Notes |
| --- | --- | --- | --- |
| `\flow(story:, …)` with a separate `\story` (AUTHORING "Flows and page order") | REMOVED | `\paginate(…){text}` | The flow sizing machinery carries over. Done (R audit): the old spelling is unknown. |
| `\occurrence(flow:, number:, before:){…}` pinning objects on generated page N (AUTHORING "Generated pages") | REMOVED | An inserted `\page` inside the paginate, or decorations | There is no way to pin art on the Nth generated page. Done (R audit): the old spelling is unknown. |
| `\region(id, x, y, width, height, inset, gutter, columns, order, on, from)` | REMOVED | The paginate's text area is its margin box in columns | Per-occurrence regions (`on: odd`, `from: 2`) have no replacement. Use separate paginates or designed pages. Done (R audit): the old spelling is unknown. |
| Repeated objects in a `\flow` body | REMOVED | `decorations:` | Done (R audit): the old spelling is unknown. |
| `\parent(id){\furniture…}` and `\flow(parent:)`, `\page(parent:)` | REMOVED | `decorations: [artwork, …]` with keys | Done (R audit): the old spelling is unknown. |
| `\parent-furniture()` paint-position marker | REMOVED | Decorations paint before page content, each in its layer | Done (R audit): the old spelling is unknown. |
| `\furniture(id, x, y, width, height, style){…}` | REMOVED | A `\frame(…){text}` inside an artwork, plus `\body` | Done (R audit): the old spelling is unknown. |
| `\override` on a page parent item, a shared flow leaf (`x, y, width, height, color, output`) or an instance leaf | REMOVED | Artwork inputs, a shorter decorations list, or detaching a copy in the editor | "There is no override syntax" (target §7). Done (R audit): the old spelling is unknown. |
| `\instance(id:, artwork:, …)` | REMOVED | The artwork's name written as a command | Done (R audit): the old spelling is unknown. |
| `\resource(id:, path:, sha256:)` | REMOVED | `\image("file", sha256:)` | Removed: an image names its file; there is no digest-only form, and Lua's `doc.figure` takes `file`. |
| `\graphic(kind: rectangle\|line, color:, stroke:, shape:)` | REMOVED | `\rectangle`, `\line`, `\ellipse`, `\path`, `fill`, `stroke`; a declared outline drawn by name | Done: `\graphic` is an unknown command. |
| `\shape(kind:, path: "M…", fill-rule:, combine:, use:)` | REMOVED | Geometry calls named with `\let`, `\path` segments, `\union`, `\intersect`, `\subtract` | Done: `\shape` is an unknown command, and a clip record `(kind: …)` no geometry. |
| `fill-rule: evenodd` | REMOVED | Non-zero only; holes come from `\subtract` | Done: `fill-rule` is an unknown option; native paint writes no fill or clip rule. |
| `\define-style(properties:, paragraph:, composition:)` | REMOVED | `\style(id, …flat properties)` | Done (R audit): the old spelling is unknown. |
| Inline `\style(named:, …){…}` | REMOVED | `\format(name, …){…}` | Same name, different role: the riskiest rename. Done (R audit): the old spelling is unknown. |
| Role-named styles `heading-N`, `caption`, `list-item`, `code`, `listing`, `link`, `outline` | REMOVED | `\style(for: \heading(level: N), …)` and so on | Done (R audit): the old spelling is unknown. |
| `\define-value(id:, value:)` | REMOVED | `\let(name: value)` | Done (R audit): the old spelling is unknown. |
| `\define-command(id, label, description, example, inputs, options, alias)` manifest, and `doc.implement` | REMOVED | `\command(id, inputs, subject, value, takes, returns){Lua}` | Done (R audit): the old spelling is unknown. |
| Manifest `enum`, `integer`, `min`, `max`, `optional` and documentation strings | REMOVED | `\choice`, and type names including `integer` | Bounds and documentation have no target spelling; richer signatures are deferred ([ROADMAP](ROADMAP.md) F11). Done (R audit): the old spelling is unknown. |
| `alias:` commands | REMOVED | None | Done (R audit): the old spelling is unknown. |
| One root `\lua` that binds implementations | REMOVED | `\lua{…}` for helpers; bodies in `\command` | Done (R audit): the old spelling is unknown. |
| `\outline(levels:)` | REMOVED | `\contents(\heading, depth:)` | Done (R audit): the old spelling is unknown. |
| `\blankline()`, a persistent empty paragraph (WHITESPACE "Persistent empty Paragraph markers") | REMOVED | None (target §11) | Large editor impact (Risks). Kept (maintainer, 24 November): `\blankline` is the one spelling of an authored empty paragraph (STATUS, R2), an accepted deviation ([ROADMAP](ROADMAP.md#open-decisions)). |
| `\code[[…]]`, `\listing[[…]]` | REMOVED | `\verb{…}`, `\verbatim{…}` with brace-nesting literal bodies and dedent | Lexer: a new literal-body mode. Literal groups remain for other commands. Done (R audit): the old spelling is unknown. |
| Stand-alone-line site rule for `\heading`, `\listing`, `\list` | REMOVED | The paragraph rule (section 1) | Done (R13): `\list`, `\verbatim`, `\figure` and `\table` stand within a line as on lines of their own; a heading keeps its line (section 1's row). |
| `label:` on headings and figures | REMOVED | The id subject | Done (R audit): the old spelling is unknown. |
| `numbered:` on headings and figures | REMOVED | `numbering:` in a style | Done (R audit): the old spelling is unknown. |
| `ordered:` on lists | REMOVED | `kind: numbered` | Done (R audit): the old spelling is unknown. |
| `url:` and `to:` on `\link`, `to:` on `\ref` | REMOVED | The subject | Done (R audit): the old spelling is unknown. |
| `library:` and `path:` on `\use`; `path:` and `face:` on `\font` | REMOVED | The subject, `file:`, `weight:`, `italic:` | Done (R audit): the old spelling is unknown. |
| The `composition: (…)` record on document, story, style and block | REMOVED | Flat properties: `composer`, `align`, `hyphenate`, `word-spacing`, `letter-spacing`, `glyph-scaling`, `protrusion` | Done (R audit): the old spelling is unknown. |
| `objective: fit-first\|score-only` and `scoring: (line-penalty, auto-hyphen-penalty)` | REMOVED | None | The target has no objective or scoring. The frozen objective fixtures and app wire words 210–217 depend on them. Kept: engine settings LANGUAGE_12 does not name keep their names (LANGUAGE_12_TASK amendment 12), an accepted deviation ([ROADMAP](ROADMAP.md#open-decisions)). |
| `strong:` and `emphasis:` properties | REMOVED | `font-weight`, `italic` | Done (R audit): the old spelling is unknown. |
| `margin-top`, `-right`, `-bottom`, `-left` | REMOVED | `margin:` insets | Done (R audit): the old spelling is unknown. |
| Transforms, clip, mask and opacity on every leaf (`VISUAL_FIELDS`, `src/publishing.c:1888`) | REMOVED | `\group` only | AUTHORING says a leaf with effects equals a group of one; the target makes that the only spelling. Done (R audit): the old spelling is unknown. |
| `translate:`, `rotate:` (clockwise), `matrix:` record | REMOVED | `x`, `y`, `rotation` (counter-clockwise), `matrix:` list | Done (R audit): the old spelling is unknown. |
| Image `fit:`, `align:`, `clip: box` | REMOVED | `\group(width, height, fit, content-align, clip: bounds)` | Removed: an image's own `fit`, `align` and `clip` are unknown fields; both `width` and `height` refuse. |
| Image `adjust: (brightness, contrast)` | REMOVED | Photo adjustments in the GUI capture a new image | Removed: `adjust:` is an unknown field; capturing an adjusted image in the editor is deferred ([ROADMAP](ROADMAP.md) F16). |
| `output: none\|proof` and `--output final\|proof` | REMOVED | `\document(non-printing: [layer])` | Removed: `output:` is an unknown field and `--output` an unknown option; View → Output is gone. |
| `\frame(story:, next:)` | REMOVED | `\story(through: [...])`, or a frame's own body | Done (R audit): the old spelling is unknown. |
| `\figure(resource:\|artwork:, width:, height:)` | REMOVED | The figure body holds one visual or block | Removed: the body holds an `\image` or a `\group`; a block body is pending. |
| `alt:` on `\figure` | REMOVED | `alt:` on `\image` or `\group` | Removed: a figure's picture holds it. |
| Sequences `(a, b,)` and `(one,)`; `(:)` as the empty record | REMOVED | `[a, b]`; `()` | Done (R audit): the old spelling is unknown. |
| The `auto` sentinel (`hyphenation: auto`) | REMOVED | Booleans and omission (P7) | Done (R audit): the old spelling is unknown. |
| Units `bp`, `texpt` | REMOVED | `pt` | `doc.bp` and `doc.texpt` in Lua too. Done (R audit): the old spelling is unknown. |
| Number exponents | REMOVED | Decimals | Done (R audit): the old spelling is unknown. |
| String escapes `\r`, `\0` | REMOVED | `\u{…}` | Done (R audit): the old spelling is unknown. |
| The Relative kind (Length ± Ratio) | REMOVED | Type error | Admitted today by `\define-value` and command options. Done (R audit): the old spelling is unknown. |
| Optional empty parentheses, `\space()`, `\page-number()` | REMOVED | `\space`, `\page-number` (P7) | Done (R): `\name()` is `EMPTY_OPTIONS`, and any command that takes no body ends its name with `{}` (GRAMMAR). |
| Generic calls with several Content inputs (`\pair{A}{B}`) and Content-valued options (`label: {…}`) | REMOVED | One body; `[[…]]` literal values | Done (R1b-3). Done (R12): a bare `{…}` in text, a group after a command's one body included, is the located syntax problem `BARE_GROUP` (22), its bytes kept (GRAMMAR "Prose and Content"). |
| `doc.join`, `doc.format` | REMOVED | `doc.show` and pinned formatting | Unsure: the target does not name them. Done: `doc.join` is unknown and `doc.format` is the `\format` constructor (LANGUAGE_12_TASK amendment 9). |
| A frame chain continuing into the story's flow | REMOVED | None | Repeated from section 3, because AUTHORING relies on it. Done: as in section 3, a story's text past its last frame is overset. |
| Non-reading stories (omitted from `reading-order`, unnumbered) | REMOVED | Omitted owners follow in page order | Done: `reading-order` moves the owners it lists to the front and the rest keep page order (AUTHORING). |

## Cross-cutting risks

### Current spellings left

The per-spelling census this analysis began with is history (git). R's audit (STATUS, row R)
found every RENAME and REMOVED spelling unknown except the ones its rows above say are kept or
pending; a removed command now appears in `tests/` only as a negative control that it is
refused. The superseded design drafts that also spelled them are removed (git keeps them). No
source spelling, and pending as one final slice after the open branches merge (maintainer, 29
November 2026; [ROADMAP](ROADMAP.md#open-decisions)): renaming the engine's, wire's and SDK's
word *graphic* for a drawn shape (`graphic-edit`, operations `graphic_edit`, `graphic_paint` and
`graphic_line`, the graphic records) and *instance* for one placed use of an artwork
(`LITRYN_PUBLISHING_NODE_INSTANCE`, the instance records) to current vocabulary.

### Risks

- **The editor's planners emit current spellings.**
  - 16 C files contain 155 string literals beginning `"\\name`. That excludes escape strings and
    the lex and parse dump tools. Some of these are recognizers or messages, but most write
    source: `\blankline` 15, `\space` 14, `\story` 13, `\shape` 12, `\page` 11, `\style` 10,
    `\define-command` 7, `\document` 6, `\resource` 5, `\font` 5, then `\override`,
    `\furniture`, `\frame`, `\flow`, `\region`, `\occurrence`, `\figure`, `\graphic`,
    `\image`, `\artwork` and others.
  - The 16 files:
    - `src/publishing.c`, `src/library.c`, `src/semantic_index.c`, `src/value_matrix.c`,
      `src/document_evaluate.c`, `src/command_manifest.c`, `src/authored_wrapper.c`;
    - `src/authored_edit_text.c`, `_paragraph.c`, `_structure.c`, `_context.c`, `_range.c`;
    - `cli/live_session.c`, `cli/editor_session.c`, `cli/native_publication.c`,
      `cli/compile_command.c`.
  - The TypeScript editor writes `\flow(`, `\story(`, `\occurrence(`, `\page(`, `\group(` and
    `\heading(` in `apps/editor/src/source_editor.ts`, `apps/publishing/browser.mjs` and
    `native.mjs`.
  - Planners also write `next:` threads (Extend to fit), `composition:(…)` fields, `translate:`
    on Move, `matrix:` on reparent, and `x`, `y` on leaves. Every one must change together with
    lowering, or Undo, replay and exact export will write unparseable source.
- **Text encoding rules change under the encoder.** The visual-typing encoder escapes a `-` that
  would complete a line-start `--` as `-\-`, and emits `\space()` for spaces that would collapse
  (STATUS "Language limits"). Under the target, `\-` is a discretionary hyphen, the comment rule
  needs `-- ` with a space, and `\(` and `\)`, `^{` and `_{` gain meaning. The encoder and the
  comment-prefix guard must change in the same step as the lexer, and typed `^{` and `\(` need
  escaping rules.
- **Incremental and reuse paths are keyed on the current model.**
  - `src/authored_update.c` replaces one root declaration per story-body edit (STATUS, row W11).
  - `cli/native_publication.c` keys retained results on stories and flows.
  - Continuation sizes "each flow once, in page order", and independent flows size independently.
  - Text moving into `\paginate{}` and `\frame{}` bodies changes the declaration-to-owner mapping.
  - Wrap, footnotes, page references (multi-pass) and `for:` styles all widen what an edit
    invalidates. Wrap and spreads couple stories across objects and pages; page references make
    a story depend on its own pagination.
  - Cold, cache-off and full-recomputation oracles must be kept for each new path (AGENTS.md).
- **Optimizer capacity.**
  - Unequal measures already exhaust the edge allowance; Field Notes keeps `composer: line`
    (STATUS "Current limits").
  - Wrap, shaped frames, drop caps, first indents, side-dependent margins and margin notes all
    create unequal measures, so they will hit the same limits on ordinary documents.
  - A default `composer: paragraph` with `hyphenate: true` (the target defaults) also differs from
    today's start-aligned, unhyphenated default.
- **Version identities and generated contracts.**
  - The app wire is at version 44, authored contract 22, inspection packet 14 and publication
    packet 16. `protocol/editor_app.json` names 22 `compositionFields`, and response words 81–245
    carry composition origins and scoring.
  - The publishing SDK operations are named after current concepts (`graphic-edit`,
    `story-flow`, `story-composer`, `style-composition`, `paragraph-composition`, `override`,
    `frame-thread`, `non-printing`).
  - The source-language compatibility identity (ROADMAP D8) and project layout profile 3 both
    change, so existing projects are refused at Open. That is acceptable under the no-legacy
    policy, but it must be deliberate.
  - `tests/test_value_matrix.c` regenerates VALUE_MATRIX and fails on drift (104 data rows).
    `tools/check_docs.py` requires every construct and field in `src/publishing.c` field tables,
    `src/command_names.h` and `src/root_declaration.h` to appear in `docs/INVENTORY.md`. Both
    gates force the documents to move together with the code.
- **Rotation sign flip.**
  - Current `rotate:` is clockwise; the target `rotation` is counter-clockwise.
  - Affected: 49 test occurrences, the fixed integer sine and cosine series, canvas handle
    gestures and reparent matrix synthesis.
  - A mechanical rename without negation silently mirrors every rotated object. A negative
    witness is needed.
- **Same name, new role.** `\style` changes from the inline scope to the declaration (280 test
  occurrences of inline `\style(`), and `tracking` changes from residual justification to fixed
  spacing (C4c-1 made the old use an unknown name, so C4c-2 cannot meet a half-migrated one).
  The inline `\style(` would pass parsing silently if half-migrated.
- **A `[[` collision.** The target admits both a literal group `[[…]]` and a list `[…]` at an
  option value, so a list whose first element is a list begins with the literal opener. This
  must be decided in the grammar before lists are implemented.
- **Invariant conflicts.**
  - **Already decided.** LANGUAGE_12_TASK §3 supersedes these, and AGENTS.md now points to it:
    no shorthand, and literal groups as the only opaque form (the target has `^{}`, `_{}`,
    `\( \)`, call values, brace-literal bodies and `|` cells); the native vocabulary list; the
    `\flow`, `\occurrence`, `\parent` and `\override` model; and manifest-plus-`doc.implement`.
  - **Decided by the maintainer (24 November):** `\include` follows InDesign's book model: a
    session edits one file, with one Source and one journal, and shows the files it includes
    read-only; "each file keeps its own source identity and history" is each file's own
    session (STATUS row "Books").
  - **Not listed there, so still open:**
    - AGENTS.md says the page tree "owns paint order by sibling order alone". The target paints
      spreads layer by layer across pages, and paints decorations per layer.
    - AUTHORING says every visual object takes the common effect fields; the target reverses
      that to `\group` only.
    - EDITOR_TYPOGRAPHY says direction has no authored setting, against `direction: ltr|rtl`.
    - The preserved W11–W12 capacity and latency requirements meet wrap, footnotes and
      page-reference passes (Summary).
  - STATUS "Language limits" still lists maths containers and source constructors as absent.
    That is correct for now, and it changes with slice A.
- **Examples and the manual.** The 51 bundled examples, `examples/starters/` and
  EDITOR_QUICKSTART encode current spellings throughout. AGENTS requires a bundled example and a
  walkthrough per user-facing capability, so each migration step also rewrites its example.
  `examples/continuation.litryn`, `field-notes.litryn`, `layers.litryn` and
  `reusable-header.litryn` depend on removed constructs (`\occurrence`, `\parent`, `\override`,
  `\instance`, `\region`).
- **Things to confirm.** These rows rest on statements not confirmed in source:
  - pre-trust rendering (DOCUMENT_EVALUATION, EDITOR_APP);
  - inline `mask: {…}` (AUTHORING versus VALUE_MATRIX);
  - `first-baseline` at a column top;
  - whether `1+2` without spaces refuses today.
