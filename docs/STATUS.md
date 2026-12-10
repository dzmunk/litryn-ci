# Current system

Litryn is a pre-release C17 document engine with a source-authoritative, canvas-first page
editor: one source language ([LANGUAGE](LANGUAGE.md)), one document model
([PUBLISHING](PUBLISHING.md)), and one reversible byte journal behind source, visual and history
commands. [EDITOR_GUIDE](EDITOR_GUIDE.md) is the launch and the walkthrough of each capability;
[ROADMAP](ROADMAP.md) holds accepted decisions and deferred designs; the performance and capacity
[requirements](EDITOR_PERFORMANCE.md#requirements) bind every change.

## Reading this file

This file is current state only: what works, where it is documented, and what is not built,
refused or broken. Git history keeps how it got here; the contracts keep the detail.

- Each area has one table and each capability one line: `| Capability | State | Contract |
  Pending, refused or broken |`. State is `works`, `partial`, `not built` or `broken`. A
  capability's line is rewritten in place when it changes, never appended to.
- **Gate marker.** A State cell may end with one `` marker: the change on that
  line is merged but has not passed the release gate yet. The coordinator removes the marker once
  the gate passes. No other gate wording appears here.
- What LANGUAGE marks **not implemented** is the remaining language work; the table below lists
  it, and the area tables say where else the engine lags.
- Problem codes (`3158`) are the engine's located diagnostics; the owning contract names each.

## Next task

1. Continue the workspace rebuild: the Properties frame, Page and paginate and the rest of what Properties shows with nothing selected, then text and styles, objects, the left panels and tools rail, Review and the dialogs, the finish, and the second review on the running editor ([EDITOR_APP](EDITOR_APP.md#workspace-rebuild)).
2. Meet the responsiveness targets: change-only installation and in-story reuse for the report and Wasm route ([EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md)).
3. Simplify: remove the optimizer's score-only selection and the publishing graph's own `composer:` parse; two more land with the rebuild ([ROADMAP](ROADMAP.md#simplifications)).
4. Composition capacity: reduce unequal-measure placement states before the last measure change, quotas unchanged ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md)).
5. Proportionate publication: per-paragraph identity so each stage's cost follows the edit ([PUBLISHING](PUBLISHING.md#proportionate-updates)).
6. Qualify the same explicit project and profile on another operating system ([VALIDATION](VALIDATION.md)).
7. Span and footnote reuse: reusable band regions and per-run page bases, then measure ([PUBLISHING](PUBLISHING.md#paragraph-flow)).
8. Block content the paragraph search places: a table in a table, a column-edge object in a cell and a table in a footnote; each needs the search to set rows inside a cell or note, or an edge block outside its row ([LANGUAGE](LANGUAGE.md) "Where blocks stand", [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md)).
9. Typing where a tolerance pass fails: it searches from the parting to the end each keystroke, its paragraph start staying open; let it converge on its kept search as a reaching pass does, and skip the attempt with retirement when the kept restart lies before the edit, each with its soundness argument ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md) "Resumed search").

## Language not implemented

Each item is stated in [LANGUAGE](LANGUAGE.md) where it belongs, marked not implemented; a form
the engine cannot build is refused where written.

| Capability | State | Contract | Pending, refused or broken |
| --- | --- | --- | --- |
| Placed PSD and AI art | not built | [LANGUAGE](LANGUAGE.md) "Image files" | refused as an image path problem naming the formats admitted |
| Wrap geometry and outline wraps of drawings | partial | [LANGUAGE](LANGUAGE.md) "Text wrap" | a `<geometry>` wrap (3121); `wrap: outline` on a PDF's or SVG's drawing, a line, an artwork use or decoration, under a clip or mask, or inside an artwork (3158) |
| Auto-size width and growing columns | not built | [LANGUAGE](LANGUAGE.md) "Auto-size frames" | a `grow` frame with no `width`, more than one column or `column-balance` (3176) |
| `glyph-scaling` with `desired` other than 100% | not built | [LANGUAGE](LANGUAGE.md) §6 | refused at the value |
| Library defaults (`\style(for: …)`) | partial | [LANGUAGE](LANGUAGE.md) "Named styles" | not built: `for:` an artwork's name, a frame's `vertical-align`, `first-baseline`, column rules and inset records on frames |
| Numbering labels | partial | [LANGUAGE](LANGUAGE.md) "Numbering, logical order and the outline" | `reset-at: page` (3171); numbering of lists a command builds; a format's fault is located at its bytes (3600, a list's 3601, a page's 3602) |
| Contents entry styles by level | not built | [LANGUAGE](LANGUAGE.md) "Numbering, logical order and the outline" | the per-level `entry-style` (an unknown option) |
| Running heads in a text owner's own text | not built | [LANGUAGE](LANGUAGE.md) "Links and references" | refused, located at the heading kind; running heads in decorations and artwork frames work |
| Notes | partial | [LANGUAGE](LANGUAGE.md) "Notes" | `reset-at: page`, endnotes collected from another text |
| Figure block body | not built | [LANGUAGE](LANGUAGE.md) "Figures" | `\verbatim` or a short frame as a figure's body |
| Blocks inside other blocks | partial | [LANGUAGE](LANGUAGE.md) "Where blocks stand" | a table inside a table; a paragraph box inside another box or in a quarter-turned cell (3301); a table in a footnote (3418, its cells set as the note's paragraphs); an object at a column's top or bottom in a table's cell (3419, standing at its anchor line) |
| Anchored objects at top or bottom | partial | [LANGUAGE](LANGUAGE.md) "Anchored objects" | not in text with footnotes, table header or footer rows, split or spanning paragraphs, the baseline grid, or balancing columns (3096); not in a table's cell (3419); a table at the top or bottom |
| Objects in text | partial | [LANGUAGE](LANGUAGE.md) "Anchored objects" | a wrap on an object in its line (3308), a figure or a table (3351) |
| Tables anchored other than above | not built | [LANGUAGE](LANGUAGE.md) "Tables" | refused at `anchor` |
| Drop cap: caret height at the cap | not built | [EDITOR_APP](EDITOR_APP.md#structure-on-the-page) | the caret takes its first line's height |
| Lua results of other kinds | partial | [LANGUAGE](LANGUAGE.md) §9 | a result other than a number's in a Content option, a style, or a field other than a colour or paint field (refused at the call) |
| Unequal-measure stories with no wrap | not built | [ROADMAP](ROADMAP.md) "Language rulings" | refused |
| Problems stand in | partial | [LANGUAGE](LANGUAGE.md) "Problems and their stand-ins" | stand-ins, marks, quick fixes, Export anyway; refused: 3004 (a library's problems), 3201 (maths only), 3251, 3273 (a guard), 3380, a missing include; not built: marks in artworks and decorations, a reference's mark, a file only Lua names, mark units in the publication record |

## Language: syntax, declarations and vocabulary

The engine implements the frozen language of [LANGUAGE](LANGUAGE.md) and [FRONTEND](FRONTEND.md#grammar); every removed spelling is an ordinary unknown name with a located diagnostic. Page geometry is summarised here only briefly.

| Capability | State | Contract | Pending, refused or broken |
| --- | --- | --- | --- |
| Names | works | [FRONTEND](FRONTEND.md) "Commands and attachment" | ASCII letters, digits, inner hyphens; `_` is no name character (`\my_note` is `\my` and text `_note`) |
| Comments | works | [FRONTEND](FRONTEND.md) "Comments and Lua" | Line comments only; `--[[` in code is a line comment; mid-line `--` in text is prose. The comment-prefix guard may over-refuse edits beside a literal payload line starting `--` |
| One body; `()` ends a command | works | [LANGUAGE](LANGUAGE.md) §12 | `()` is accepted after any command and ends its name before text; `{}` is always a body, so after a bodiless command it is `CONTENT_COUNT` (16) and on a content command the formats-nothing warning; the editor writes `()` only where the next character needs it |
| Bare braces in text | works | [FRONTEND](FRONTEND.md) "Prose and Content" | Bare `{…}` is `BARE_GROUP` (22); a braced option value is `CONTENT_VALUE` (21); literal braces are `\{` `\}`. Code contexts leave a group to its reader (root Content 3006) |
| Values and arithmetic | works | [FRONTEND](FRONTEND.md) "Values" | Plain decimals only; escapes `\"` `\\` `\n` `\t` `\u{…}`; binary `+`/`-` without spaces is `OPERATOR_SPACING` (23); length ± percentage is a type error; `bp`/`texpt` unknown; where an option takes a list one item may stand alone ([VALUE_MATRIX](VALUE_MATRIX.md#one-item-lists)), and the editor writes a list of one so |
| Angles | works | [PUBLISHING](PUBLISHING.md#exact-values) | `deg` makes an Angle; rotations and gradient `angle` take only an Angle, every other field refuses one where written; Lua passes rotation as degrees |
| Literal groups, `\verb`, `\verbatim` | works | [LANGUAGE](LANGUAGE.md) "Literal text" | No monospaced face by default: a style names the catalogue's JetBrains Mono or IBM Plex Mono; `\verb` shows a tab as one space; literal inputs edited in Source; inline code is hyphenated; Source highlights literal groups only after a name or in options |
| Semantic index records | works | [LANGUAGE](LANGUAGE.md) "Limits", [EDITOR_APP](EDITOR_APP.md) "Names" | none: titles, labels, ids, styles and figure kinds are held whole however long, in the index, the publishing graph and the editor's wire |
| Numbered elements | works | [LANGUAGE](LANGUAGE.md) §8 "Numbered elements" | Numbered by default where the number is presented; items and notes take ids and are `\ref` and page-reference targets; `contents: false` on headings, figures and tables; equations take `anchor: above`, `align`, `span` (a number with `align: end` 3345); every counter's `start` 1–4294967295 |
| One spelling per concept | works | [LANGUAGE](LANGUAGE.md) §5 | `inside` and `outside` are the binding-relative sides for `margin:`, `anchor:` and `wrap-side:`; a line record's `position: inside \| center \| outside` says where a stroke stands, and `align` only where text or a box stands across its measure |
| Reserved command names | works | [LANGUAGE](LANGUAGE.md) §12 "Names" | One list, every built-in command (`\tab` and `\blankline` among them) and the planned names, refuses a `\command`, `\artwork` or outline `\let` so named |
| Command subjects | works | [LANGUAGE](LANGUAGE.md) §3 "The command rule" | A subject is written first or by its one name (`id`, `name`, `to`, the applied value's name); lowering reads both alike. Twice 3330, a second unnamed value 3314; the editor writes the short form |
| Root admits declarations only | works | [PUBLISHING](PUBLISHING.md#the-root) | Root text and bare Content are located diagnostics (3006), decided without executing anything |
| `\let` shared values | works | [PUBLISHING](PUBLISHING.md#shared-values) | Quantities, colours, lines, outlines, strings of any length, records, lists; `name.field` (3173); a value named like a `\use` library is 3168; `\edition` shows a string as read-only text |
| Block content in every block body | partial | [LANGUAGE](LANGUAGE.md) "Where blocks stand" | headings, lists and drop caps stand in items, cells and notes, lanes in upright cells and footnotes. Not built: a table in a table, an object at a column's top or bottom in a cell (3419, standing at its anchor line), a table in a footnote (3418, its cells set as the note's paragraphs) |
| Limits | works | [LANGUAGE](LANGUAGE.md) "Limits" | every bound in one table with its reason and problem, implementation bounds marked |
| Value functions | works | [SCRIPTING](SCRIPTING.md) "Declarations" | `\command(name, inputs:, value: expr)` needs no trust; calls nest as deep as the syntax lets them, held by the graph's depth quota |
| Lua commands | works | [SCRIPTING](SCRIPTING.md#commands) | `takes:`/`returns:` enforced (incl. `returns: visual`); ≤128 inputs; `\lua{}` only at the root (a located refusal elsewhere); an undeclared name is an unknown command, trusted or not. PUC Lua 5.1 (Wasm) shares the `0`/`-0` literal |
| Lua `doc` surface | works | [SCRIPTING](SCRIPTING.md#native-content-construction) | `doc.<command>` with underscore options; exact lengths; `doc.kind`; `doc.fr(n)` column shares; `doc.figure`/`doc.table` bodies; named colours of any space (spot included) by name |
| Libraries and books | works | [LANGUAGE](LANGUAGE.md) "Project-local libraries" | `\use` is the only source of qualified names; library dependencies have depth one; `\include` composes a book; an included file is read-only and edited in its own session |
| Styles and cascade | works | [LANGUAGE](LANGUAGE.md) "Named styles" | `\style`, `\format`, `\block`, `for:` selectors by specificity, `base:`; one inheritance rule: text, paragraph and composition properties come from the nearest enclosing element that sets them, a table included, visual ones never; `entry-style` unknown (deferred) |
| Text owner's starting style | works | [PUBLISHING](PUBLISHING.md#paginate-and-page-order) | `text-style:` on a paginate, story or frame with its own text; a text owner takes no `style:` or `composition:` (composition is a wrapping `\block`) |
| Inline formatting and atoms | works | [LANGUAGE](LANGUAGE.md) "Prose and formatting" | `\strong` `\emph` `\strike` `\underline` `\color` `\nobreak` `\space(kind)` `\newline` `\tab` `\-` `\--`; an empty body warns (4600, Remove); Backspace after an explicit space refuses; a hyphen typed after `\-` refuses; typing at once after deleting a format's text writes it again |
| Headings, lists, quotes, contents | works | [LANGUAGE](LANGUAGE.md) "Native headings" | `\contents(\heading \| \figure \| \table, depth:, page-numbers:)`; `\heading(contents: false)` |
| Blocks inside a paragraph | works | [LANGUAGE](LANGUAGE.md) "Blocks inside a paragraph" | List, verbatim, figure, table, quote, equation stand within a paragraph; a heading, `\block`, `\contents` or `\endnotes` ends the paragraph before it and starts one after it wherever it is written; continuing text is tagged `Continues`. Refused: one inside a formatting command (3318, 3320) |
| Figures | partial | [LANGUAGE](LANGUAGE.md) "Figures" | Body holds one picture (a bare `\image`, artwork use or group) and at most one `\caption`, above or below, with a `label-separator` (3603); `width` with `height` 3013; not built: a block body (`\verbatim`, a short frame), `anchor: inline` on a figure, a margin note's caption, clips beyond `bounds`, other group options |
| Links and references | works | [LANGUAGE](LANGUAGE.md) "Links and references" | Targets: headings, figures, tables, equations, pages, frames, stories, paginates (2001 if none); `show:` label (default), number, title, label-title ("1.3 The ford"), page; into non-printing content 2003. Running heads in body text refused (deferred) |
| Page-dependent text | works | [LANGUAGE](LANGUAGE.md) §7 | `\page-number`, `\page-count`, `\ref(show: page)`, contents page numbers settle in at most four passes, else located error 3077 |
| Numbering and counters | partial | [LANGUAGE](LANGUAGE.md) "Numbering, logical order and the outline" | not built: `reset-at: page` (3171), one Reference to… picker over every target kind, a Style field per numbered element |
| Numbering in the editor | works | [EDITOR_GUIDE](EDITOR_GUIDE.md) "Counters" | Properties' Numbering sets each kind's numbering, restart, label style and mark style (one the kind takes already is removed) and an element's own numbering, start and style; Page's **As before it** and an emptied **Start at** remove a page producer's `numbering:` and `start:` |
| The document's style | works | [LANGUAGE](LANGUAGE.md) "Root configuration and values" | none: `\document` takes text, paragraph and composition properties, the root of text inheritance; Document Settings and Edit Style write its options, or a new `\document(…)` |
| Document identity | works | [LANGUAGE](LANGUAGE.md) §7 | `\document(title:, author:, description:, keywords:)`, each of any length, written to PDF Info; Properties → Document with nothing selected, an emptied field removing its option |
| Print colour and output layers | works | [LANGUAGE](LANGUAGE.md) §7 | `cmyk-profile:` output intent, `overprint:`, black text is K100; `\document(non-printing: layer)`. Without a profile, opacity and masks blend in RGB; a story on printing and non-printing frames is refused |
| OpenType feature properties | works | [TEXT_COMPOSITION](TEXT_COMPOSITION.md) "Shape keys and font selection" | `default` is the face's own behaviour (`caps: default`, `figures: default`, `figure-spacing: default`); `caps`, `figures`, `figure-spacing`, `ligatures`, `kerning`, `fractions`, `ordinals`, `swash`, `stylistic-sets`, `features: ["tag", "-tag"]`, also in Lua |
| Name walk per graph build | partial | [FRONTEND](FRONTEND.md) | Every graph build walks every authored node once (value uses, figure pictures, spot inks); not incremental or lazy, so no capacity claim rests on it |
| Colour values and gradients | works | [LANGUAGE](LANGUAGE.md) §5 "Paint" | RGB, gray, CMYK, Lab, spot, `\tint`, linear and radial gradients; misuse and print values finer than 0.01 are located refusals; not built: gradient midpoints |
| Drawn shapes and geometry values | works | [PUBLISHING](PUBLISHING.md#drawn-shapes) | `\rectangle` `\ellipse` `\line` `\path` (≤4096 segments), booleans, named outlines; `\graphic`/`\shape` unknown. Selection bounds ignore arrowheads and outside strokes |
| Lines, corners, edges, paragraph box | works | [PUBLISHING](PUBLISHING.md#the-paragraph-box) | Problems 3067–3072. The editor writes a style's box, not a `\block`'s options; a boxed block stands in a cell; one inside another or in a turned cell refuses (3301) |
| Visual leaves and `\group` | works | [PUBLISHING](PUBLISHING.md#visual-composition) | Only a group transforms, fits, clips, masks; groups, images, shapes take no id. A nested group's bounds ignore its own clip and box; a line's stroke width is not counted |
| Page model (brief) | works | [LANGUAGE](LANGUAGE.md) §7 | `\paginate`, `\story(through:)`, frame text, artworks with inputs, decorations, `size:`/`margin:`/`bleed:`, `area:`, layers, spreads, binding, misuse located; A4 pages and a 4mm gutter unless written |
| Paragraph typography vocabulary | works | [TEXT_COMPOSITION](TEXT_COMPOSITION.md) | tabs, leaders (3078), drop caps (3079), indents (3080), split (3081–3083), span (3084, 3086), first-line style (3087), baseline grid (3088), ranges, `tracking`, spaces in `em`; desired glyph scaling refused (`UNSUPPORTED`) |
| First indents after headings | works | [LANGUAGE](LANGUAGE.md#indents) | the first paragraph of a text or footnote and one after a heading take no inherited first indent; `indent-after` on nine elements, their styles or `for:` styles (elsewhere located); Properties' Indent the next paragraph; not built: `next-style` |
| Notes | partial | [LANGUAGE](LANGUAGE.md) "Notes" | uncollected endnote 2004; unplaced text 3091; a break or span in a footnote 3090, a table there 3418; footnote area options 3366–3368; not built: notes in the outline |
| Tables | works | [LANGUAGE](LANGUAGE.md) "Tables" | any number of columns, and cells spanning any number of columns and rows, written or built in Lua; `anchor` other than `above` refused; a quarter-turned cell with a footnote mark, spanning table or edge object, and a list in a turned cell, refused by decision, each set upright (3155) |
| Warning channel | works | [LANGUAGE](LANGUAGE.md) §12 | Warnings 4001–4004, 4006, 4015, 4040–4042, 4047 never block output; none |
| Accepted deviations | works | [ROADMAP](ROADMAP.md) "Accepted deviations" | `\blankline` and `scoring` kept. Internal words *graphic* and *instance* (wire, SDK, records) not yet renamed; neither is a source spelling |
| Source writing by the editor | works | [EDITOR_APP](EDITOR_APP.md) | Escapes only `\` `{` `}`; a `--` at a line start is written `\--`; `\space` where a space would collapse; Readable or Compact generated source. Completion offers declared commands only |

## Pages, frames, placement and images

Objects anchored in text, text wrap, shaped, aligned, growing and path frames, the page box, sides, spreads and layers, and placed image files.

| Capability | State | Contract | Pending, refused or broken |
| --- | --- | --- | --- |
| Anchored above, `align` | works | [LANGUAGE](LANGUAGE.md) "Anchored objects" | none; a sized `\group`, figure or table on its own lines; every object across its column (`above`, `top`, `bottom`) centred by default, a figure, table, equation, group or image alike; Structure form's Anchor and Align |
| Inline objects | works | [LANGUAGE](LANGUAGE.md) "Anchored objects" | `alt` not in tagged PDF; Copy/Cut of a selection holding one refused; Enter/Delete beside one with no Text beside, and typing or Enter across one, refused |
| Object options in text | works | [LANGUAGE](LANGUAGE.md) "Anchored objects" | every kind takes its page options with `anchor`, `align` and `span`; `area` and `layer` 3304 at the option; a use stands in its line with its inputs |
| Top and bottom of column | works | [LANGUAGE](LANGUAGE.md) "Anchored objects" | 3096 with footnotes, table header/footer rows, split or spanning paragraphs, the grid, balance, 3305 in a footnote and 3419 in a table's cell, each standing at its anchor line; a table at top/bottom not built |
| Margin notes (`outside`/`inside`) | works | [LANGUAGE](LANGUAGE.md) "Anchored objects" | from any text, beside a wrap too; 3107 off the page, past its bottom margin or last in its text; a caption and `align` refused |
| Free objects (`anchor: free`) | works | [LANGUAGE](LANGUAGE.md) "Anchored objects" | from any text, taking no room, wrap none unless written; `align`, `span`, a figure or a table refused; written first in a turned cell's paragraph 3155, first in a path's text it takes a line there, as a margin note; in repeated rows only by the written row |
| Object `span` | works | [LANGUAGE](LANGUAGE.md) "Anchored objects" | span on an inline object or margin note (`UNSUPPORTED_PROPERTY_VALUE`) or out of range refused; with top/bottom 3096 |
| Text wrap on page objects | works | [LANGUAGE](LANGUAGE.md) "Text wrap" | shapes, images, lines, paths, groups, artwork uses, decorations and inside artworks; clips narrow the box, masks do not; a wrap geometry (3121) and a frame's own wrap not built |
| Wrap on objects in text | partial | [LANGUAGE](LANGUAGE.md) "Text wrap" | refused: `wrap: outline` (3158), in its line (3308), on a figure or table (3351); one written last takes its own line (3352); not built: a styled wrap (ignored), the wrap forms for an object in text (Source only) |
| Wrap editing | works | [LANGUAGE](LANGUAGE.md) "Text wrap" | shape inspector's Wrap, Wrap gap, Wrap side; Layers' Text wrap form for groups, uses and decorations; inside an artwork only in Source |
| `wrap: outline` | works | [LANGUAGE](LANGUAGE.md) "Text wrap" | vector shapes, groups and images with alpha; 3158 on a PDF or SVG drawing, a line, a use or decoration, under or over a clip or mask, inside an artwork |
| Text on both sides (`wrap-side: both`) | works | [LANGUAGE](LANGUAGE.md) "Text wrap" | no stretch left empty (a too-wide word loosens or overfills a line); right-to-left stretches run left to right; Up/Down step in reading order past a formatting wrapper |
| Footnotes beside a wrap | works | [LANGUAGE](LANGUAGE.md) "Text wrap" | a wrap reaching the note area refused at its first note line (3159); footnotes in shaped or path frames 3122 |
| Top/bottom objects beside a wrap | partial | [LANGUAGE](LANGUAGE.md) "Text wrap" | taken only where no moved line meets a wrap, else 3160; composing moved lines at their final band not built |
| Other text beside a wrap | not built | [LANGUAGE](LANGUAGE.md) "Text wrap" | tables, split or spanning paragraphs, the grid 3122; list 3161, drop cap 3162, first-line style 3163, balance 3164 (3122 in shaped and path frames) |
| Wrap limits | partial | [LANGUAGE](LANGUAGE.md) "Text wrap" | a line meeting stacked wraps with no room goes below the lowest; turned clips wrap their upright bounds |
| Shaped frames (`shape:`) | works | [LANGUAGE](LANGUAGE.md) "Shaped frames" | on a page, in groups, in artworks; both sides of a notch; inspector Shape; resize refused; 3134; text is plain paragraphs (3122) |
| Artwork frames | partial | [LANGUAGE](LANGUAGE.md) "Shaped frames" | no `inset`, `columns` or `gutter`; their text takes no caret or click in the page (edited in the artwork's source) |
| `vertical-align` | works | [LANGUAGE](LANGUAGE.md) "Frame alignment" | 3165 for another word or with `shape`; 3135 with `along`; other than `top` refused beside a wrap, the grid, a top/bottom object or a span; `justify` with tables, split paragraphs, drop caps |
| `first-baseline` | works | [LANGUAGE](LANGUAGE.md) "Frame alignment" | 3166 for another word, a negative length or with `shape`; 3135 with `along`; refused in a story a wrap reaches, holding a shaped frame, or with a top/bottom object |
| Auto-size frames (`grow`) | works | [LANGUAGE](LANGUAGE.md) "Auto-size frames" | 3176: auto width, more than one column, `column-balance`, with `shape`/`along`/`area`/`height`, in an artwork, beside a wrap or bottom object; past the bleed warns 4006 |
| Frame with no owner | refused | — | `FRAME_OWNER` (no body, in no `through:`); write `\frame(…){}` (warning 4004) |
| Text on a path (`along:`) | works | [LANGUAGE](LANGUAGE.md) "Text on a path" | side, start/end, `path-align`, five `path-effect`s; in groups and artworks; 3135; plain paragraphs only (3122) |
| Path text editing | works | [LANGUAGE](LANGUAGE.md) "Text on a path" | caret, selection, clicks through the turn; inspector Shape/side/align/effect; caret on an empty path line not built |
| PNG | works | [LANGUAGE](LANGUAGE.md) "Image files" | every colour type, depth, interlace; APNG 3219, `cICP` 3220, unusable colorimetry 3218, a repeated colour chunk 3064 |
| JPEG | works | [LANGUAGE](LANGUAGE.md) "Image files" | other codings or 4 components without Adobe marker 3092; unusable profile 3093; file bytes kept past EOI |
| TIFF | works | [LANGUAGE](LANGUAGE.md) "Image files" | first image only; JPEG-in-TIFF 3221, other compression 3222, other forms 3223; no Convert to PNG (browsers decode no TIFF) |
| Colour, orientation, resolution | works | [LANGUAGE](LANGUAGE.md) "Image files" | ICC carried as `/ICCBased`, `gAMA`/`cHRM` calibrated; EXIF orientation applied; density from JFIF, EXIF, XMP, `pHYs`, else 72 ppi |
| Placed PDF pages | works | [LANGUAGE](LANGUAGE.md) "Image files" | paint in PDF only (preview draws the box); 3097–3106; re-read every build (no cache); structure tree not carried; a figure picture shows page 1's crop box |
| Placed SVG | works | [OUTPUT](OUTPUT.md) "Placed SVG drawings" | read into native paint; 3108–3118; whole drawing read every build (no id index or cache) |
| Damaged and large files | works | [PUBLISHING](PUBLISHING.md#immutable-image-paint) | cut short 3215, damaged 3216, out of memory 3217; no fixed size limit; refusals name their problem |
| Other formats | refused | [LANGUAGE](LANGUAGE.md) "Image files" | PSD, AI and HEIC not read; WebP, GIF, BMP, AVIF converted to PNG by the image tool and Dependencies, refused in the Publishing panel's image form |
| PDF image output | works | [PUBLISHING](PUBLISHING.md#immutable-image-paint) | level-6 deflate is slow on large smooth PNGs with alpha |
| Preview transport | works | [PUBLISHING](PUBLISHING.md#immutable-image-paint) | each picture sent once per digest; projects and recovery carry files as uncompressed base64 JSON |
| Dependencies and repair | works | [PUBLISHING](PUBLISHING.md#immutable-image-paint) | Open holds a refused image; Repair image…, Convert to PNG, Replace, Accept changed; Repair at the image tool's refusal not built; a trim keeps a written `height:` |
| Low-resolution warning | works | [PUBLISHING](PUBLISHING.md#immutable-image-paint) | 4015 for a PNG or JPEG printing under 150 ppi on a printing page |
| Page box | works | [LANGUAGE](LANGUAGE.md) §7 | bleed by edge, slug, paper colour; 3052; Paper and Slug editable only with a paginate; a designed page's bleed by edge only in Source |
| Sides and side breaks | works | [LANGUAGE](LANGUAGE.md) §7 | next left/right page, blank pages (inserted by the sides rule, never a warning), 3175, side-dependent `area:` (3053 on a group); blank pages have no editor action |
| Spreads and document layers | works | [LANGUAGE](LANGUAGE.md) §7 | 3054, 3055; per-layer Hide and Lock; moving content to a layer only in Source; dropping onto a layer and part-row actions not built; a paginate's text ignores Hide |
| Optional page ids | works | [PUBLISHING](PUBLISHING.md#paginate-and-page-order) | `@paginateN`, `@pageN`, `@@paginateN/k`; pages are no `\ref` target; SDK client refuses `@` ids; after Undo of a page move the chosen page stays |
| Master pages, Detach, mask tool | works | [PUBLISHING](PUBLISHING.md#source-authoring-assistance) | Detach refuses `not-copyable`, `decoration-order`, `layered` cases (decoration with inputs, a Lua command call) |

### Open defects

- After Supply or Replace in Dependencies, a row's uses and placed resolution show the previous publication's until the list is shown again.
- Duplicating a placed PDF page writes no `pdf-page:` or `pdf-box:`, so the copy shows page 1.
- After a bottom block first in its column, its anchor paragraph keeps its space-before below the column's top.
- A paragraph break at the very start of a story whose first paragraph holds a footnote is refused by the session.
- The wrap journey's first click on the jetty's handle is sometimes not taken (the stage retries).
- Problem 3120 (`WRAP_OBJECT`) is reached by no source.

## Styles, typography and document structure

One cascade serves text, paragraph, counter and object properties: an element's own options, then its `style:` chain, then `for:` styles. Paragraph composition is the paragraph optimizer's, with one scoring model at every alignment.

| Capability | State | Contract | Pending, refused or broken |
| --- | --- | --- | --- |
| Style cascade and option classes | works | [LANGUAGE](LANGUAGE.md) §6 "Named styles" | a style setting an element-only option `3167`; one namespace for `\let`, styles, artworks, commands, `\use` (`3168`); not built: a warning for a property an element lacks |
| Own property options on elements | partial | [LANGUAGE](LANGUAGE.md) §6 "Named styles" | works on `\heading`, `\list`, `\item`, `\caption`, `\quote`, `\block`, a `\cell` (its paragraphs' options), text properties on `\link`/`\verb`; `\table` and `\row` set their text through `style:`; not built on `\equation`, `\contents`, notes, Lua-made elements |
| Element `style:` in the editor | works | [EDITOR_GUIDE](EDITOR_GUIDE.md) "Styles: one cascade" | The Styles dock's row menu › Apply to Heading, List or Figure at the caret, on the page or in Source (the element round the caret); No style takes it away; object and marker styles are written in Source |
| Object styles | works | [LANGUAGE](LANGUAGE.md) §6 | frames, shapes, groups, images, uses, `\table`, `\row`, `\cell` (written or bare); two unrelated `3169`, unknown name `3170`; not built: `for:` an artwork, frame alignment and rule in styles, frame insets, leaf effects, library object styles |
| Wrap through object styles | works | [LANGUAGE](LANGUAGE.md) §5 "Text wrap" | ignored on frames and objects in text; a styled `wrap-gap`/`wrap-side` applies only beside a `wrap`; None over an own `wrap:` removes it, so a style's wrap then shows (a second None turns it off) |
| Figure kinds and lists of figures | works | [LANGUAGE](LANGUAGE.md) "Figures" | any number of kinds, each counted apart; `\contents(\figure(kind: …))`; Outline → List of figures; a figure's `style:` gives counter options only |
| List markers | works | [LANGUAGE](LANGUAGE.md) "Lists" | `marker` (1 to 15 bytes) and `marker-gap` (absolute or `em`, default 0.5em), the bullet "•" at every level, else `3172`; an item set in lanes has its marker beside its first lane; not built: markers on Lua-made lists |
| List kinds | works | [LANGUAGE](LANGUAGE.md) "Lists" | `kind: bulleted` (default) or `numbered`; refused: `numbering:` or `start:` on a bulleted list (3349), `marker:` on a numbered list (3350); Outline's list fields refuse the other kind |
| Fixed spaces | works | [EDITING](EDITING.md#whitespace-and-line-breaks) | ordinary spaces beside `\space(kind)` merge into it; plain `\space` is an ordinary space |
| Natural size and x/y defaults | works | [LANGUAGE](LANGUAGE.md) §5 | `x`/`y` default 0; located refusals 3013, `OBJECT_HALF_BOX`, `OBJECT_BOX`, `OBJECT_EXTENT`, `ANCHOR_SIZE`; an artwork with geometry inputs under `fit`/`arrange` `3065` |
| Placed pictures size alike | works | [LANGUAGE](LANGUAGE.md) §5 "Placed pictures size alike" | an image or an artwork's use takes one of `width` or `height`; both 3013 at the second; a use with no natural size 3310; a decoration takes none |
| Artwork uses in text | partial | [LANGUAGE](LANGUAGE.md) "Anchored objects" | every anchor a group holding it takes, set as that group (Insert → Artwork in Text places one in its line); a call in text written `anchor: above`, `top` or `bottom` beside text on its line 3320, whatever it names; not built: `\body` text |
| Anchored objects beside other structure | partial | [LANGUAGE](LANGUAGE.md) "Anchored objects" | not built: top and bottom objects beside footnotes, repeated rows, lanes, spans, the grid and balance; tables anchored other than above |
| Alternative text in tags | partial | [LANGUAGE](LANGUAGE.md) "Figures" | an object in text with `alt` is a `Figure`, in its line or anchored, without it an artifact; captions read where written; not built: `alt` on page-tree images, groups and uses |
| Image alpha wrap | works | [LANGUAGE](LANGUAGE.md) "Text wrap" | `wrap: outline` follows a PNG's alpha; PDF or SVG drawing `3158`; a transparent PNG with no supplied outline fails layout unlocated; other wraps refused (`3121`, `3122`, `3160`, `3161` to `3164`) |
| Editing beside objects, marks and `\ref` | works | [EDITING](EDITING.md#presentation-flow) | delete, Enter, paragraph style, composition beside inline objects, note marks, `\ref`, maths; Backspace just after a mark takes it with its note; Backspace after an anchored object takes it whole; a cell's or item's paragraph holding an object refuses paragraph styles |
| Planned commitments parse-checked | works | [EDITING](EDITING.md#profiles) | paragraph-style, page, Layers and structural plans adding problems are refused unchanged; the general edit's rewrites are checked paragraph-scoped, failing as internal errors; the typing, Enter and deletion planners are not reparsed (needs staged token and syntax updates) |
| Paragraphs after `\block` | partial | [LANGUAGE](LANGUAGE.md) §12 "Paragraphs" | text before or after a heading, `\block`, `\contents` or `\endnotes` on its line is a paragraph of its own; refused: a paragraph style on a paragraph sharing its source paragraph with a heading |
| Character transforms | works | [TEXT_COMPOSITION](TEXT_COMPOSITION.md) "Character transforms" | `baseline-shift`, `horizontal-scale`, `vertical-scale`, `slant`; out of range or wrong kind refused at the value; none |
| Capitals | works | [LANGUAGE](LANGUAGE.md) §6 | `caps: all`; small capitals from `smcp`/`c2sc` or synthesized at 70%; lines under synthesized letters step; a prose script in `caps: all` decides on letters as written; no synthesis without the script-glyphs callback |
| `italic: toggle` and `\emph` | works | [LANGUAGE](LANGUAGE.md) §6 | `\emph` flips the surrounding style; in source, libraries, Lua and Edit style; `\strong` stays idempotent; none |
| Font catalogue | works | [LANGUAGE](LANGUAGE.md) "Font catalogue" | not built: the font picker with previews; a family name only Lua computes is not seen |
| Family lists and the release fallback | works | [LANGUAGE](LANGUAGE.md) "Selection" | Han text with no language warns (4067); the scan sees literal lists and the files' characters, not Lua-computed text; not built: colour emoji, vertical CJK |
| Fonts into the project | works | [LANGUAGE](LANGUAGE.md) "Fonts" | restricted faces refuse PDF, PDF/X-4 and SVG (3360, exit 7) without an embedding licence; preview-and-print faces warn (4065); a collection index it lacks 3361; Add fonts from this computer needs Chromium's local font access |
| Weights, widths, variable faces | works | [TEXT_COMPOSITION](TEXT_COMPOSITION.md) "Shape keys and font selection" | `\font` declares a face by text's own names, `font-weight:` and `font-width:`; no synthesis; colour and bitmap faces `3250`, off-axis `3251`, `\font` weight outside 100–900 `3252`; instances in use omit SVG-artwork and maths glyphs |
| Strong over weight scopes | works | [EDITING](EDITING.md#formatting) | bold from weight 700; Strong off inside a 700+ scope refused; the library single-Text Strong planner (unused by the editor) refuses a `\format` ancestor |
| OpenType `features` | works | [LANGUAGE](LANGUAGE.md) §6 "Fonts" | tags on or off; a tag a named property owns refused (`LITRYN_TYPOGRAPHY_OWNED_FEATURE`); not built: feature values (`"cv01=2"`, no spelling) |
| Optical kerning | works | [TEXT_COMPOSITION](TEXT_COMPOSITION.md) "Optical kerning" | not built: kerning across a style change and in right-to-left runs; variable-face outlines rounded to whole units, untested |
| Hyphenation packs | works | [TEXT_COMPOSITION](TEXT_COMPOSITION.md) "Packs on first use" | each language's patterns a digest-checked pack read on first use (browser: the declared languages' packs fetched together before composing, a composition's own request the fallback; held offline, File › Keep All Languages Offline); unavailable pack 4042, retried online |
| Hyphenation languages | works | [TEXT_COMPOSITION](TEXT_COMPOSITION.md) "Language tags" | a tag finding no pack is set unhyphenated (4041); Romanian excluded (no redistribution permission found) |
| Hyphenation over multi-code-point letters | not built | [TEXT_COMPOSITION](TEXT_COMPOSITION.md) "Alphabets" | as, bn, gu, hi, kn, ml, mr, or, pa, ta, te, sa, cu, la-x-classic, la-x-liturgic, cop, th: patterns over combining marks or zero-width joiners need a matcher over clusters; their text is set unhyphenated and warns (4041) |
| Language list | works | [TEXT_COMPOSITION](TEXT_COMPOSITION.md) "Language tags" | every language of the release's table by name and tag, marked hyphenation or none, lines breaking between words (Thai, Lao, Khmer, Burmese) and held offline; not built: quotes and sentence rules by language (no language sets them) |
| Dictionary line breaking | works | [TEXT_COMPOSITION](TEXT_COMPOSITION.md) "Dictionary line breaking" | Thai, Lao, Khmer and Burmese break between the words of ICU's pinned word lists, read on first use beside the hyphenation packs; a list not to be had warns once per script (4066); not built: inter-character justification for these scripts |
| Hyphenation settings | works | [LANGUAGE](LANGUAGE.md) §6 | exceptions 3260, `hyphenate-zone` 3261; unhyphenated text in a language with no patterns warns (4041) |
| Alignments | works | [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md) "Justified last lines" | `start-justify`, `center-justify`, `full-justify`; `justify-all` refused as unknown; none |
| Ragged and saturated line scoring | works | [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md) "Ragged lines", "Integer scoring" | none |
| Justified hyphenation and spacing | works | [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md) "Hyphen frequency" | glyph scaling first, counted in the fit; hyphen penalty 100 justified, 5 ragged (unwritten: by alignment), with consecutive and final costs; searched first without hyphens where that proves the lines; Hyphen penalty a slider from Better spacing to Fewer hyphens |
| Optical margin alignment | works | [TEXT_COMPOSITION](TEXT_COMPOSITION.md) "Optical margin alignment" | `protrusion-amounts` per character first, editable in Properties and Edit Style, then the face's own `lfbd`/`rtbd` amounts, else microtype's; end-aligned and centred lines hang at their aligned edges; never into a first-line indent, from a drop cap or toward one beside it |
| Leading and the first baseline | works | [LANGUAGE](LANGUAGE.md) "Frame alignment", [TEXT_COMPOSITION](TEXT_COMPOSITION.md) "Line geometry" | `leading` 1.2em of each paragraph's own size; a column's first line drops its extra leading, its baseline the larger of the body's leading above the baseline and its ascent; a line on a path, an object's and a note's keep their own height |
| Warnings where composition breaks its rules | not built | [LANGUAGE](LANGUAGE.md) "Problems and their stand-ins" | decided: located warnings, grouped per paragraph, for lines outside word spacing after glyph scaling, overfull lines, unkept orphans or widows and an exceeded hyphen limit, listed in Problems with a highlight view; only 4040 (beyond twice the ranges) warns |
| Keeps | works | [LANGUAGE](LANGUAGE.md) §6 | `keep-with-next` any count of lines (headings 1), `keep-together`, `orphans` and `widows` 2 unless written (0 off); a widow takes lines from the column before, which ends early; orphans and widows stand aside in a region too small for them (a path, a one-line frame), recorded on the paragraph for the warnings above; none |
| Balanced lines | works | [LANGUAGE](LANGUAGE.md) "Justification", [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md) "Ragged lines" | `balance-lines`, on in a heading's built-in look: fewest lines, then the most even, words moved rather than hyphenated; under `composer: line` such a paragraph takes the paragraph composer; ignored when justified |
| Hyphens across columns and pages | partial | [LANGUAGE](LANGUAGE.md) "Hyphenation" | `hyphenate-across: true \| false \| spread`, the Book starter `spread`; not built: a warning where the hyphen stays (with composition warnings); beside footnotes, in span bands and under column balancing, which re-places lines after the search |
| Breaks between paragraphs | works | [LANGUAGE](LANGUAGE.md) "\space, \newline, \tab, \nobreak, \blankline, \break" | `\break(page \| column \| frame \| left \| right)`; Ctrl+Enter page, Ctrl+Shift+Enter column, Insert › Frame Break; Backspace after or Delete before removes one; left and right without a binding 3700; none |
| Lines beyond tolerance | works | [LANGUAGE](LANGUAGE.md) §6, [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md) "Tolerance passes" | a paragraph setting a line past twice its justification ranges' stretch or its rag zone, or overflowing, sets it and warns (4040) in `litryn compile` and Problems; a line within twice them sets without a warning; none |
| Relative lengths | works | [LANGUAGE](LANGUAGE.md) §6 | `em` leading, spaces, indents and `marker-gap`; desired glyph scaling refused, located |
| Writing direction | works | [TEXT_COMPOSITION](TEXT_COMPOSITION.md) "Writing direction" | `direction: ltr \| rtl` (`auto` refused); mirrored `box-width`, tabs, drop caps; a cap against its paragraph's direction refused (`UNSUPPORTED_CLUSTER_BOUNDARY`) |
| Paragraph capacity | partial | [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md) "Window of lines" | every paragraph composes, none refused for its search's work; width retirement or the window of lines bounds every pass, protrusion, unequal measures and glyph scaling or letter spacing across them; not built: signed glyph advances (retirement assumes additive widths) |
| Memory per glyph | partial | [OUTPUT](OUTPUT.md) | shared typography records, prepare by reference, inspection in parts; not built: smaller per-glyph records (display ~232 bytes, inspection 112, edit 96, packet 160, SVG 40), SVG pages in one growing buffer |
| Typography presets and inspector | works | [TEXT_COMPOSITION](TEXT_COMPOSITION.md) "Source scopes and checked edits" | Book body, Narrow column, Display heading, each style and starting set writing only what changes its target's inherited value; local edits need one nonempty source paragraph; mixed selections, grouped owners, generated output, ambiguous forwarding refused |

### Open defects

- A right-to-left paragraph whose Latin text opens with a lone quotation mark as its drop cap is refused unlocated with `protrusion: true`.

## Paint, effects and maths

Group effects (blend, shadow, glow, feather), the paint values of lines, text and boxes, placed SVG text, and maths. Effects are the one rasterized paint; everything else is vector.

| Capability | State | Contract | Pending, refused or broken |
| --- | --- | --- | --- |
| Group `blend` | works | [PUBLISHING](PUBLISHING.md#processing-order) | Sixteen PDF/CSS modes; another value is `3095`. A blended group cannot be ungrouped. Layers' Blend, example Blend modes |
| Blend colour space | works | [OUTPUT](OUTPUT.md) "Print colour" | With `\document(cmyk-profile:)` blending and isolated groups use DeviceCMYK, otherwise DeviceRGB; the preview always blends in RGB |
| `shadow` and `glow` | works | [PUBLISHING](PUBLISHING.md#processing-order) | Paint: any colour (RGB, grey, CMYK, Lab, spot) or, when blurred, a gradient spanning the effect's pixels. Refused: `3128` form, `3129` gradient at `blur: 0`, `3130` negative blur |
| Hard shades (`blur: 0`) | works | [PUBLISHING](PUBLISHING.md#processing-order) | Vector copy in the shade's ink: fills, strokes, text as glyph outlines, transparent images through an alpha mask. Text copies are paths; one shared form per glyph is not built |
| `feather` | works | [PUBLISHING](PUBLISHING.md#processing-order) | A soft mask from the group's coverage; a length that is not positive is `3130` |
| Effect content | works | [PUBLISHING](PUBLISHING.md#processing-order) | Covers fills, any stroke and pen, text and `text-stroke`, objects in text, transparent PNG/TIFF, masks, artwork uses, placed SVG and nested effects. A placed PDF page is `3131` (needs a PDF content reader) |
| Effect placement | works | [PUBLISHING](PUBLISHING.md#processing-order) | Drawn once per occurrence in page space under turned, scaled or fitted parents, in artworks, mask bodies and artworks set in text. `3132` remains for text inside a mask's body and a singular map |
| Effect size | works | [PUBLISHING](PUBLISHING.md#processing-order) | No pixel, edge or mask ceilings; `3133` only past 65,536 px a side, 256 in of blur, 2^23 samples or 2^20 dash pieces. The scene quota is unbounded, so a huge effect at a fine blur ends in process out-of-memory |
| Effect cache | works | [PUBLISHING](PUBLISHING.md#processing-order) | Live-session reuse keyed byte for byte; glyphs keyed by font-set namespace, face and glyph; publication `verify` rasterizes again; cache-off stays the cold route. Pixels kept as an indexed, deflated PNG |
| Effects in the editor | partial | [EDITOR_GUIDE](EDITOR_GUIDE.md) "Shadows and glows" | Layers sets Shadow, Glow and Feather. Hiding or isolating a layer leaves its group's shadow shown; tree actions do not check effects, so one can commit a document refused at the option until Undo |
| Page options on objects in text | works | [LANGUAGE](LANGUAGE.md) "Anchored objects" | a group's arrangement, transform, mask, opacity, blend and effects and an image's `pdf-page` and `pdf-box`, in text or as a figure's picture (Lua's too), draw it as the same object in an artwork, placed as that artwork's use at its box or natural size; none |
| Group `skew` | works | [PUBLISHING](PUBLISHING.md#processing-order) | An angle below 90deg (x shear) or `(x:, y:)`, between turn and scale; `matrix:` beside it 3415, the map left out. Layers' Skew starts empty (the group record carries no skew back) |
| Group `arrange` | works | [PUBLISHING](PUBLISHING.md#processing-order) | `row`, `column`, `grid` with `columns`/`rows`, `gap`, `content-align`. `3185` for bad forms; a child without exact bounds `3063`; moving an arranged child refused |
| `clip: outline` | works | [PUBLISHING](PUBLISHING.md#geometry-values-and-clipping) | Union of the children's areas (never strokes). `3186` for no area, a use or text inside, a nested own clip, or past shape limits. Curve bounds are exact extremes |
| Column rules | works | [LANGUAGE](LANGUAGE.md) "Column rules" | `column-rule:` on `\frame` and `\paginate`, in each band of columns beside columns holding its lines, from the band's top to its last line's foot, none across a spanning paragraph; shaped and path frames have none. `join`, `position`, arrowheads refused. The frame inspector shows no current value |
| Text lines | works | [OUTPUT](OUTPUT.md) "Strike rules" | `underline`, `overline`, `strike` take a line (paint, width, offset, dash, gradient); under- and overlines skip ink. `cap`, `join`, `align`, arrowheads refused; `strike` in a first line's style is `3087` |
| Text `overprint:` | works | [VALUE_MATRIX](VALUE_MATRIX.md) | `none`, `fill`, `stroke`, `both`; unset keeps the built-in-black rule; text lines knock out. Lua `doc.format` and library styles take it |
| `text-stroke` | works | [OUTPUT](OUTPUT.md) "Text strokes" | Page-space pen over the fill; library styles and Lua `text_stroke` take it. One colour: a gradient paint refused; a first line's style refuses it (`3087`) |
| Gradient text | works | [OUTPUT](OUTPUT.md) "Gradient text" | Spans the frame's box; library styles and Lua take it. A `text-stroke` without its own paint is refused (located typography refusal, no problem code) |
| Gradient strokes and lines | works | [LANGUAGE](LANGUAGE.md) §5 | Every line: shapes, frames, edges, `\let` lines, box strokes, table and column rules, text lines; `3061` bad gradient. Not built: gradient `text-stroke`, a library text line in a gradient, Lua gradient lines, midpoints |
| Named corner, edge and inset records | works | [LANGUAGE](LANGUAGE.md) §3 | `\let` records on rectangles, frames, paragraph, table, row and cell boxes. `3070`/`3071` at a bad use; a library's qualified record is not resolved; inspector edits refuse named records as relationships |
| Edges on rounded boxes | works | [LANGUAGE](LANGUAGE.md) §12 | Edges run along each corner arc, meeting on the diagonal; four alike equal the whole stroke |
| Paint editing in the inspectors | works | [EDITOR_GUIDE](EDITOR_GUIDE.md) "Boxes" | Per-corner Corner, shape Stroke, paint via a frame's `style:`, Hide with a frame's paint, Extend copying paint, Duplicate keeping all options (an arranged child or an included file's shape refuses it) |
| Lines, links and boxes on path text | works | [LANGUAGE](LANGUAGE.md) "Text on a path" | Bent rules, per-cluster link quads, paragraph boxes as ribbons under every path effect. A list, drop cap or table in path text stays `3122` |
| Placed SVG text layout | works | [OUTPUT](OUTPUT.md) "Placed SVG drawings" | `tref`, `x`/`y`/`dx`/`dy`/`rotate` lists, `textPath`, `textLength`, `xml:space`, strokes, spacing, clips. `3115` misplaced elements, `3108` malformed, `3116` em spacing. Spacing on a `textPath` is unchecked against browsers |
| Placed SVG gradients | works | [OUTPUT](OUTPUT.md) "Placed SVG drawings" | Gradient fills of any number of stops, and dash lists of any length; on text in user or text-box units; elliptical radial gradients. Focal points, spreads and gradient strokes are `3116`; `3118` past the grid; a negative radius `3108` |
| Placed SVG `text-decoration` | works | [OUTPUT](OUTPUT.md) "Placed SVG drawings" | Shorthand with styles, thickness, skip-ink, from containers, bent on stretched paths; its colour is ignored (SVG 2). Longhand attributes and a decorated `tspan` with its own opacity or clip are `3116` |
| Letter spacing by character unit | works | [TEXT_COMPOSITION](TEXT_COMPOSITION.md) "Fixed tracking" | `tracking` and SVG `letter-spacing` go between grapheme clusters, never inside; spaced text drops optional ligatures; the justification `letter-spacing` range keeps them |
| Prose scripts `^{…}`/`_{…}` | works | [LANGUAGE](LANGUAGE.md) "Scripts in prose" | OpenType `sups`/`subs`/`sinf` or synthesized 7/12; nesting; Type → Superscript/Subscript. Not built: a pressed menu state; IBus may claim Ctrl+. |
| Inline maths and `\equation` | works | [LANGUAGE](LANGUAGE.md) "Maths" | Litryn's closed notation (LaTeX's spellings) in STIX Two Math 2.13, laid out by [TEXT_COMPOSITION](TEXT_COMPOSITION.md) "Maths"; numbered equations read by `\ref`; `\limits` puts limits above and below in a line. `3150` unknown name, `3151` malformed, `3152` `&`/`\\` inline, `3153` no face or glyph |
| `math-font` | works | [PUBLISHING](PUBLISHING.md#objects-in-text) | A text property; library styles and Lua's `doc.format` take it. A family neither declared nor the release's (its maths face or a catalogue maths family), or a face without MATH, is `3154` |
| Maths sites | partial | [LANGUAGE](LANGUAGE.md) "Maths" | Inline maths in notes, cells, headings and captions (reset in contents, running heads, `\ref`), scripts, includes; equations in notes, items, quotes. Refused: `\equation` in a heading, caption or script; maths in a Lua heading or caption |
| Maths tagging | works | [OUTPUT](OUTPUT.md) "Tagged PDF profile" | Each formula is a `Formula` with its notation as `/Alt` and ActualText, read once when broken |
| Maths breaking and justification | works | [LANGUAGE](LANGUAGE.md) "Maths" | Breaks after an outer Bin (700) or Rel (500); `\nobreak` keeps it whole; medium and thick spaces stretch in justified lines; a broken formula edits as one object; none |
| Maths accents and kerns | works | [PUBLISHING](PUBLISHING.md#objects-in-text) | MATH kerns on scripts; `\hat` and `\tilde` widen over wide bases; `\bar`, `\vec`, `\dot` stay fixed; `\widehat` is not a name |
| Inline-object capacity | works | [TEXT_COMPOSITION](TEXT_COMPOSITION.md) "Inline objects" | The search index certifies lines holding objects and maths glue. Ragged text has no reconstruction certificate, so a reshaped break beside a wrap is composed at each place |

## Books, Lua, names and output

A book is one document composed from the files its root `\include`s name, each file keeping its own Source and history. Lua runs only under an explicit grant bound to the Lua bytes the document reaches.

| Capability | State | Contract | Pending, refused or broken |
| --- | --- | --- | --- |
| Books: `\include`, nesting, one graph and PDF across files | works | [LANGUAGE](LANGUAGE.md) "Books: included files" | refused: malformed 3123, included twice 3124, `\document` in it 3125, cycle 3126, past 16 levels 3156; not built: incremental composition |
| Problems in an included file | works | [LANGUAGE](LANGUAGE.md) "Books: included files" | CLI prints `path:line:column`, `--json` adds `file`; the editor locates them at the `\include`; the detached inspector shows an empty range for included mappings |
| Editing a book: every command kind, pages, page order, frame fit | works | [PUBLISHING](PUBLISHING.md#the-root) | another file's target refuses tree refusal 25 `included`, every file unchanged; new objects go on the file's own `\page`s, not on generated pages |
| Book-level transaction (Label and page-tree Rename) | works | [EDITOR_APP](EDITOR_APP.md) | one Undo step; never writes an unparsable file; Undo refuses if a file was supplied anew; not built: deleting a frame another file's `through:` lists (refuses `included`) |
| A file opened within its book, siblings, Back to book, reload and recovery | works | [EDITOR_APP](EDITOR_APP.md) | the main file's bytes are a read-only snapshot taken at Open; a main file no longer reaching the file is 3157 |
| Lua in a book: any file, one grant, one Lua state | works | [SCRIPTING](SCRIPTING.md#trust) | a second root `\lua` setup is refused in its file; untested: Lua-valued option calls in a book and the use inspector's book routing |
| Library values, fields, spot inks, text and note styles, outlines | works | [LANGUAGE](LANGUAGE.md) "Project-local libraries" | refused: other spot fallback 3195, the document's colour naming it otherwise 3059, cycle 3030, renaming a library outline; a bad style value located in the library |
| Library styles for the paragraph box and every object property | works | [LANGUAGE](LANGUAGE.md) "Project-local libraries" | the object's own option wins; library styles are read-only in the editor; an edged stroke on a non-rectangle refused (hint `EDGE`) |
| Library artworks | works | [LANGUAGE](LANGUAGE.md) "Project-local libraries" | its frames' text takes no caret and is edited in the library's session; a document using one composes every file on each edit, as a book does |
| Named lists as `dash:` and `column-widths:` (document or library list, record or line field) | works | [LANGUAGE](LANGUAGE.md) "Prose and formatting" | a wrong item or length refused at the name (3067 for a dash); a colour name in a library's list reaches Lua read in the caller's names |
| Lua standard functions and `doc` constructors for every text command, notes, figures, page fields | works | [SCRIPTING](SCRIPTING.md) "Native Content construction" | no `string`, `table` or transcendental `math`; Lua spells no line value (`underline`, `strike` are Booleans) |
| Command input and result kinds | works | [SCRIPTING](SCRIPTING.md) "Declarations" | a CMYK, Lab, spot or tint colour, gradient or outline written out in a call is refused (pass a `\let` name); a value or visual result in text is refused |
| Lua-valued options | partial | [SCRIPTING](SCRIPTING.md) "Results of other kinds" | numbers, lengths and angles anywhere, colours and paints in colour fields, every kind in a `\let` or artwork input; 3197, 3037, 3198, 3199, 3200, 3274; not built: another kind in a Content option, a style or another field |
| Visual results (`returns: visual`, `doc.place`, `doc.deg`) | works | [SCRIPTING](SCRIPTING.md) "Visual results" | no visual 3270; no `doc.frame`; a visual differing from the graph's refused (`GENERATED_UNDRAWN`); a file only Lua names is missing at the call |
| Trust bound to the Lua bytes reached; Needs trust blocks and stand-ins | works | [SCRIPTING](SCRIPTING.md#trust) | untrusted: stand-ins warn 4010, facts, preflight, proof and export refused, CLI needs `--evaluate`; not built: frame fitting and the canvas overlay wait for trust |
| Lua results kept across revisions | partial | [SCRIPTING](SCRIPTING.md#lua-valued-options) | not built: bounding the kept table (grows per distinct argument); a refused build reruns its Lua; two tree walks per revision for the digests but after typing into a story's text |
| An undeclared name under trust | works | [SCRIPTING](SCRIPTING.md) "Bodies and helpers" | none: an unknown command located at its name, decided before Lua runs |
| Shapes and visual calls in text and as a figure's picture | works | [LANGUAGE](LANGUAGE.md) "Anchored objects" | refused: `area`, `layer`, a shape with no exact size (`DRAWN_EXTENT`), `x`/`y` on a figure's shape; shapes spelled alike share an owner, so edited in text only |
| Objects in any text: headings, captions, notes, table header and footer rows, repeated text | works | [LANGUAGE](LANGUAGE.md) "Anchored objects" | a `\body` in a use's or decoration's body is an unknown command |
| `x`/`y` nudges on objects in text, captioned figures and tables | works | [LANGUAGE](LANGUAGE.md) "Anchored objects" | an em nudge refused |
| Margin notes in their line, kerning and optical kerning across them | works | [LANGUAGE](LANGUAGE.md) "Anchored objects" | with a caption or `align` refused; 3107 where it cannot stand |
| Wrap on an object written in text | partial | [LANGUAGE](LANGUAGE.md) "Text wrap" | see "Wrap on objects in text"; editing its wrap from a form not built (Source only) |
| An object in its line with `alt` tagged as a `Figure` | works | [OUTPUT](OUTPUT.md) "Tagged PDF profile" | without `alt` it is paragraph content; no box in a turned cell |
| Artwork inputs | works | [PUBLISHING](PUBLISHING.md#reusable-compositions) | an input of every type stands wherever a value of it is read; each use draws one instance per distinct set of values; 3196, 3049; a required `geometry` input and `symbol` refused (3049) |
| Artwork used in text with inputs and text frames | works | [LANGUAGE](LANGUAGE.md) "Anchored objects" | one with a text frame in repeated text 3019; 3273 if production places differ (a guard, no known case) |
| Use inspector (Layers, operation 92) | partial | [EDITOR_APP](EDITOR_APP.md) | Source only: decoration inputs, values over 127 bytes, a use in another file or in text; planners do not refuse an artwork leaf field naming an input |
| `\body` anywhere in an artwork frame's text | works | [PUBLISHING](PUBLISHING.md#reusable-compositions) | none |
| One element-id namespace | works | [LANGUAGE](LANGUAGE.md) §12 | a page, frame, story or paginate named like another 3271; a text element's id is the duplicate-id problem |
| What a style applies | works | [LANGUAGE](LANGUAGE.md) "Named styles" | a style applying nothing on its element, or a `for:` style on what it names, is problem 3280; a property no use of the style applies is one warning, 4047, at the property, a wrap option applying only where its object wraps; a Lua command's or library's style is not judged by the document's uses |
| A bare name is read by its option | works | [LANGUAGE](LANGUAGE.md) "Names" | no reserved list; a `\let` or artwork input named like a word of its option's kind 3272; a `\choice` mixing words and values 3365 |
| `\ref` and `\link` to pages, frames, stories, paginates | works | [LANGUAGE](LANGUAGE.md) "Links and references" | `show: number` or `title` on one invalid; artwork ids are no targets; a non-printing story's link stays plain text; no target 2001 |
| WebP, GIF, BMP, AVIF converted in Supply, Replace and the image form | works | [EDITOR_GUIDE](EDITOR_GUIDE.md) "JPEG images" | none |
| PDF bookmarks, Note and Span tags, MathML associated files | works | [OUTPUT](OUTPUT.md) "Tagged PDF profile" | not built: bookmark depth setting (every level written); no Strong or Em elements (PDF 1.7) |
| Release selection | partial | [PUBLISHING_SDK](PUBLISHING_SDK.md) "Compile flags and rendering entry points" | `--release 2026.1`; unknown release exit 2, wrong default or maths face exit 5; not built: editor and project chooser |
| PDF/X-4 export (CLI `--pdf-standard x4`, Export dialog) | works | [OUTPUT](OUTPUT.md) "PDF/X-4" | refused 3225 to 3233; ICC 4.3 and 4.4 warned 4020; not done: external preflight (Acrobat, pdfToolbox, veraPDF) |
| Nested scripts and maths in scripts; broken-formula caret | works | [LANGUAGE](LANGUAGE.md) "Scripts in prose" | too deep 3201, set at the deepest exact size (maths there refused); an equation in a script refused; untested: maths in a script in a live session |
| Placed SVG percentages, nested viewports, `use`; Crop tool's faint copy | works | [OUTPUT](OUTPUT.md) "Placed SVG drawings" | other percentages 3116; bad `overflow` or bad `use` 3108; past 16,384 elements or 64 levels 3118 |
| Placed SVG text in declared fonts | works | [OUTPUT](OUTPUT.md) "Placed SVG drawings" | 3115: no declared family or face, a missing glyph, right-to-left or mixed-script runs |
| PDF compression with a compressor sized to its longest stream, shortest numbers, an effect's paint one pixel under its PNG soft mask, decode-only libpng; object streams and a cross-reference stream | works | [OUTPUT](OUTPUT.md) "PDF output size", "PDF file structure" | `--pdf-uncompressed` writes streams as they are; no linearization; no qpdf or veraPDF check |
| PDF text in embedded subset fonts (Type 0, Identity-H, widths per cluster, ToUnicode), in reading order where paint allows | works | [OUTPUT](OUTPUT.md) "PDF fonts", "PDF text order" | a stroke on gradient text is drawn as an outline; text painted under a later overlapping shape keeps paint order; a face forbidding subsetting is embedded whole; no veraPDF or PDF/UA check |
| PDF form boxes and SVG mask regions bound their paint at any zoom (gradient strokes, groups, masks) | works | [OUTPUT](OUTPUT.md) "Outline backend", [PUBLISHING](PUBLISHING.md#processing-order) | none |
| Direct calls in linear time and memory | works | [FRONTEND](FRONTEND.md) "Publication and limits", [EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md) "Direct calls" | not reduced: lowering's syntax cache and scratch vectors, the remaining peak |

## Editor and workspace

The editor is a canvas-first page editor over one authoritative source and journal; it runs the C session either in a native host or in the browser (Wasm). The workspace is rebuilt area by area to the design in EDITOR_APP "Workspace rebuild".

| Capability | State | Contract | Pending, refused or broken |
| --- | --- | --- | --- |
| Workspace shell | works | [EDITOR_APP](EDITOR_APP.md#workspace-rebuild) | not built: the dock's other tabs, the tools rail, the Review workspace, the palette |
| Workspace rebuild | partial | [EDITOR_APP](EDITOR_APP.md#workspace-rebuild) | not built: the rest of Properties, the left panels, Review, the dialogs, the finish; the second review not held |
| Properties with nothing selected | partial | [EDITOR_APP](EDITOR_APP.md#workspace-rebuild) | the page's numbering and paginate page box, the document, paper and output, composition and layers; not built: decorations and page order |
| Properties for text | partial | [EDITOR_APP](EDITOR_APP.md#workspace-rebuild), [GUI controls](EDITOR_APP.md#gui-controls) | sections by task, Enabled switches; not built: box switch, number fields; several paragraphs read, not written; refused: a scope holding other paragraphs, a fill naming no colour (3325), a numbering style setting nothing (3280); a caret in markup shows none |
| Edit Style | works | [EDITOR_APP](EDITOR_APP.md#workspace-rebuild), [GUI controls](EDITOR_APP.md#gui-controls) | a library's style is read-only |
| Styles dock | works | [EDITOR_GUIDE](EDITOR_GUIDE.md) "Styles: one cascade" | not built: groups by kind, use counts, Duplicate, Delete, Show in Source |
| Commands at the caret | works | [EDITOR_APP](EDITOR_APP.md#commands-at-the-caret) | generated text takes none; an insert with no caret in text is disabled with its reason; Heading, List and Quote take the caret's paragraph, a story's first and last too, and an empty paragraph |
| Messages | works | [EDITOR_APP](EDITOR_APP.md#messages) | none |
| What still needs Source | partial | [EDITOR_APP](EDITOR_APP.md#commands-at-the-caret) | by design: the source text, a formula's rewrite, a commented value, a library's styles; not built, each refused with its reason: artwork declarations and bodies, path and flattened text, segment resizing, decorations by page, moving table cells and the rest listed there |
| Rebuild decisions | partial | [EDITOR_APP](EDITOR_APP.md#workspace-rebuild) | Write/Design/Review built (Review shows Problems under the canvas); not built: Proof and Press presets, Adjust Image… copy, table cell selection and Insert Row/Column, history step kinds, multi-object sets |
| App guard rails | works | [EDITOR_APP](EDITOR_APP.md#enforcement) | `tools/editor_architecture.mjs` ratchets layers, cycles, DOM lookups, sizes, storage, writers, hooks and tokens against `apps/editor/architecture-baseline.json`; hook map `tests/editor_hook_map.json` |
| Store, command registry, keymap | works | [EDITOR_APP](EDITOR_APP.md#one-state-owner) | Session and publication slices mirrored from their services; selection (formats, subject, page), `model` (the publishing graph, the composition and the caret's paragraph as read), feedback and workspace slices; every command runs through the core services, none by dispatch name |
| Keyboard map | partial | [EDITOR_GUIDE](EDITOR_GUIDE.md) "Keys" | Follows Word/Google Docs (Ctrl+Y, Ctrl+U, Ctrl+H, Ctrl+K, Ctrl+P, Ctrl+Alt+1/2/3), Ctrl+` source pane, Ctrl+=/-/0 zoom, Ctrl+Shift+1/2/3 workspaces; Ctrl+Backspace/Delete delete by word on the page; Ctrl+Home/End and PageUp/PageDown move the caret, the view following; discretionary hyphen menu-only |
| Tokens, kit, fonts, icons, theme | works | [EDITOR_APP](EDITOR_APP.md#components-from-the-kit) | Tokens, kit, gallery; Inter, JetBrains Mono, Lucide vendored with digests; System/Light/Dark in View; dialogs and panels not yet on the kit |
| Status bar and Document Info | works | [EDITOR_GUIDE](EDITOR_GUIDE.md) "The shell" | problems light, Ln/Col while Source is open, engine state only when it needs attention, Fit page, page arrows, the recovery item; File › Document Info… (name, kind, encoding, problems, Undo steps); not built: the tool hint (with the tool rail) |
| Left panel tabs | works | [EDITOR_GUIDE](EDITOR_GUIDE.md) "The shell", "Layers walkthrough", "Lists, links, references and figures" | Pages, Layers, Outline tabs (Window menu; Write opens Outline; kept per browser); icon rows; row menus; thumbnails under their paginate or page; Outline tree (H1 to H6, Tables and Figures groups, Promote and Demote); not built: a Notes group |
| Number fields | works | [EDITOR_GUIDE](EDITOR_GUIDE.md) "Number fields" | typed arithmetic (`12+2`, `*1.5`, `/2`) and one step per wheel notch in the focused field; not built in Properties: the preview while stepping, the inherited placeholder, the colour well, the icon group and a section's Enabled switch (gallery only) |
| Test hooks | works | [EDITOR_APP](EDITOR_APP.md#components-from-the-kit) | Journeys select only `data-test` hooks (`area.action`, `menu.<command>`); SDK sample pages keep their own selectors |
| New, starters, Fit and Extend | works | [EDITOR_GUIDE](EDITOR_GUIDE.md) "Starter files, Fit and Extend" | New copies `examples/starters/blank.litryn` (one empty `\paginate`, A4); Report, Fixed page, Editorial and Book copied with no relation, written as the examples are; Fit frame to text and Extend to fit write plain source |
| Empty and unplaced source | works | [EDITOR_GUIDE](EDITOR_GUIDE.md) "Empty, unplaced and unowned sources" | Empty source shows an empty state, paged output reports no pages (exit 8); a story in no frame is reported unplaced and blocks export |
| Text on the page | works | [OUTPUT](OUTPUT.md) "Explicit editable geometry" | Carets in translated, rotated, scaled and overlapping frames; a singular frame refuses with Show in Source; Home/End go to the line's logical ends, Shift+Home/End across inline pictures and maths |
| Selection by unit | works | [EDITOR_APP](EDITOR_APP.md#selection-by-unit) | UAX29 words and sentences with no locale tailoring; the Source pane keeps CodeMirror's word and line clicks |
| Touch selection | works | [EDITOR_APP](EDITOR_APP.md) "Touch selection" | proven under emulation only, not on a real phone; the phone's own selection bar is not offered over the page's painted text |
| Pinch zoom | works | [EDITOR_APP](EDITOR_APP.md#pinch-zoom) | Firefox on Linux with `apz.gtk.touchpad_pinch` may zoom before the page sees the gesture; a real touchpad there unmeasured |
| Caret | works | [EDITOR_APP](EDITOR_APP.md#the-caret) | a loaded document's caret: at its first text, or where it rested when this tab had it open before; an undone object change does not select its object |
| Editing beside structure | works | [EDITING](EDITING.md#the-general-edit) | The general edit takes what planners refuse (headings, blocks, items, wrappers, links, cells, notes, literal text, a cell to text outside its table). Refused: a typed CR; by design, Enter in a caption above its picture (a figure holds no paragraph between them; Shift+Enter breaks the line) |
| Drawing tools | works | [EDITOR_GUIDE](EDITOR_GUIDE.md) "Shapes" | on a paginate's page Rectangle, Ellipse and Line write the shape free before the line under the drag; Frame and Image there refuse |
| Objects in text in Select, Layers and Properties | works | [EDITOR_APP](EDITOR_APP.md) "Objects in text" | a path or a visual call only moves; on the page only a free one is chosen, one in its line from Layers |
| Free object grips: eight, Shift, Alt, turning over | partial | [EDITOR_APP](EDITOR_APP.md) "Objects in text" | drawn while dragged; the session takes a move and the bottom right grip alone, so another grip, Shift, Alt or a box turned over refuses; a line turned up or left of its start, or level, has no size in text (3310) |
| Floating objects: Float, dragging a call, re-anchoring | works | [EDITOR_APP](EDITOR_APP.md) "Objects in text" | freed where painted, its call at the nearest line's start; a free one moved to a line of another paragraph anchors there, a nudge along its line keeps it; Select drops one not free at the drop caret; off a paginate's text a freed one stands at its line's start |
| Composition editing | works | [PUBLISHING](PUBLISHING.md#visual-composition) | Handles under the world matrix, Crop, Fit, Fit once, View → Output. Not built: Flip gesture, region handles beyond a drag, drag autoscroll, overrides of rotate/opacity, selecting an instance on the page |
| Page tree and Layers | works | [PUBLISHING](PUBLISHING.md#layers) | Drag to restack, group, clip and mask, group inspector, read-only decoration and use rows; no group duplication; a decoration's canvas copies take no handles (edit in Source or Page → Decorations…) |
| Shared values and Dependencies | partial | [EDITOR_GUIDE](EDITOR_GUIDE.md) "Shared values walkthrough" | No control binds a field to a value (Source only); fixing fields and the gesture are two Undo steps; Recovery restores located files only at editor-written paths |
| Project-local libraries | works | [EDITOR_GUIDE](EDITOR_GUIDE.md) "House style: a shared library" | File → Dependencies supplies, edits (own scope, not the document's Undo), restores and downloads library files; none |
| Outline, references, figures | works | [PUBLISHING](PUBLISHING.md#figures-and-placed-images) | no figure conversion action; `\outline` entries are not links; generated entries appear after trust with no rename |
| Typography controls | partial | [TEXT_COMPOSITION](TEXT_COMPOSITION.md) "Layout explanations" | Why here? and each field's supplier on its mark; local mutation needs one nonempty source paragraph; mixed selections, grouped owners, generated output, ambiguous forwarding are limited; no composer explanation chain |
| Generated content and trust | works | [SCRIPTING](SCRIPTING.md) "Declarations" | Trust is explicit; generated text is read-only with real forwarding only; the generated-report browser journey and its Wasm route are unrun |
| Placed images | partial | [PUBLISHING](PUBLISHING.md#immutable-image-paint) | PNG, JPEG, TIFF, PDF pages and SVG placed; WebP/GIF/BMP/AVIF converted to PNG; Repair image…; PSD and AI refused; HEIC deferred; real-file acceptance corpus not built |
| Export and print output | works | [OUTPUT](OUTPUT.md) "PDF/X-4" | Proof PDF, SVG, tagged profile, Download PDF/X-4 (refusals `3225`–`3233`, ICC 4.3/4.4 warning `4020`); no conformance validator or external preflight claimed; PDF/X-1a not planned |
| Live publishing journeys | works | [PUBLISHING](PUBLISHING.md#authoritative-model) | Nine journeys on native and browser-owned Chrome/Firefox, Field Notes four-page walkthrough; projects carry layout profile 3, older ones refused at Open; no InDesign parity or commercial-print claim |
| Browser-owned execution | works | [EDITOR_APP](EDITOR_APP.md) "Browser-owned execution" | C session in a Web Worker with PUC Lua 5.1.5; HTTPS or loopback; edits offline once loaded, starts offline once a visit let the service worker hold the release; no cross-tab sessions; browser storage may be evicted |
| Local recovery | works | [EDITOR_APP](EDITOR_APP.md#local-recovery) | Status bar item (off, on, last copy's time) opens the list; keeps the last acknowledged exact checkpoint; Restore opens an untrusted document with empty history; drafts and full history are not recovered |
| Publication transport | works | [PUBLISHING](PUBLISHING.md#update-transport) | A superseded publication drains; at most two transfers, each with a 15-second deadline; obsolete results never install, stale pages take no input |
| Product routes and builds | works | [DEVELOPMENT](DEVELOPMENT.md) "Build profiles" | Native host and Wasm, Chrome and Firefox on Linux; native and editor (Lua 5.1) profiles, CTests on Apple silicon macOS and Windows x86-64 (host over HTTP); other OS unqualified; core needs no C++ or providers; editor profile adds LuaJIT, HarfBuzz, PNG, `LITRYN_BUILD_PARAGRAPH_OPTIMIZER=ON` |
| Standalone compile and SDK | works | [PUBLISHING_SDK](PUBLISHING_SDK.md) | `litryn compile` writes PDF, SVG or facts byte-equal to the session; the SDK/headless host is experimental |
| Fonts with no option | works | [PUBLISHING_SDK](PUBLISHING_SDK.md) "Compile flags and rendering entry points" | none |
| Quiet compile | works | [VALIDATION](VALIDATION.md) "Standalone compile" | a run of `litryn compile` that succeeds prints nothing; problems and warnings print on stderr; `--verbose` adds the report of what the run used and the release fallback notes, which `--json` keeps; none |
| Compile output naming | works | [VALIDATION](VALIDATION.md) "Standalone compile" | `litryn compile notes.litryn` writes `notes.pdf` beside the input; `-o` names the output and `-o -` writes it to standard output with `--format`; `--check` writes nothing; none |
| Compile messages and close names | works | [PUBLISHING_SDK](PUBLISHING_SDK.md) "Compile flags and rendering entry points", [VALIDATION](VALIDATION.md) "Standalone compile" | text that is not UTF-8 is 3380 at its bytes, with no editor quick fix |
| Compile help | works | [PUBLISHING_SDK](PUBLISHING_SDK.md) "Compile flags and rendering entry points" | none |
| Watch and new | works | [PUBLISHING_SDK](PUBLISHING_SDK.md) "Compile flags and rendering entry points", [VALIDATION](VALIDATION.md) "Standalone compile" | the Wasm build refuses `--watch` |
| Public hosting | works | — | Optional manual hosting of exact master commits; documents stay in memory and need explicit download |

## Performance and capacity

Targets are frozen in [EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md) "Responsiveness", which also holds every measurement; unmet targets are the named blocker.

| Capability | State | Contract | Pending, refused or broken |
| --- | --- | --- | --- |
| Small documents, native Chrome | works | [EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md) "Visual-first endpoint definitions" | Field Notes, the 14-page report and about 25 pages meet caret and preview in the latest native Chrome headless measurements; Firefox lanes not remeasured |
| Typing in a 100-page story | broken | [EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md) "Typing latency" | keystroke to caret several times its target on every route; stages outside PUBLISHING's paragraph-local edit (Enter only unspaced) walk the whole story; not built: the rest of [exact pages](ROADMAP.md#proportionate-publication), mark units; tiling at 800% unmeasured |
| Pages past the viewport | works | [PUBLISHING](PUBLISHING.md) "Pending pages" | display, capture and paint stop at the viewport's, the edit's and the caret's page and the rest complete once the session is quiet; repeated footer rows and unpainted pages publish whole; a batch in flight delays input |
| Frozen complete schedule | broken | [EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md) "Frozen schedule" | misses caret and preview on every Field Notes lane and on the report; not run on the current engine |
| Browser-owned Wasm caret | broken | [EDITOR_APP](EDITOR_APP.md) "Browser-owned execution" | Field Notes after idle misses the 100 ms caret target; whole-story layout alone takes about a frame in Wasm |
| Browser app load | works | [EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md) "Load on a slow link" | Content-named Brotli and gzip files, a service worker holding one release for repeat and offline starts, the maths face and catalogue families on first use; Firefox compiles the engine on every visit; Lua and the image codecs stay in the engine |
| Releases stay reachable | works | [EDITOR_APP](EDITOR_APP.md) "Serving the browser app" | the prototype server prunes by count, not by the release lists |
| One reload after a deploy | works | [EDITOR_APP](EDITOR_APP.md) "Serving the browser app" | the only page open says *Updating Litryn…* until the new release is held, then starts it; with other pages open the held release starts |
| Burst and Undo drain | partial | [EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md) "Frozen schedule" | burst drain missed on Wasm Chrome; acknowledgement missed on the report and long paragraph in Firefox |
| Reflowing keystroke, 50 pages | broken | [PUBLISHING](PUBLISHING.md#proportionate-updates) | every later page is rebuilt, sent and staged, so the caret misses its target |
| Typing feel (key to caret) | partial | [EDITOR_APP](EDITOR_APP.md#the-caret), [EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md) "Measured limits" | held keys miss the per-key target on every lane, by far at 100 pages; no key lost, no backward or hidden caret frame |
| Typing in a long paragraph | partial | [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md) "Resumed search" | a search resumes before the edit and replays the last edges once it converges; lines built as before pass their regions and cells; drop caps, lanes, spans or forced first lines resume nothing; a failing tolerance pass searches to the end |
| Typing at 550 pages | broken | [PUBLISHING](PUBLISHING.md#proportionate-updates) | stages re-prove unchanged paragraphs and pages, so a keystroke misses its target |
| Page-moving edit at 550 pages | broken | [PUBLISHING](PUBLISHING.md#proportionate-updates) | each moved page's paint unit is sent, hashed and staged whole |
| Footnoted stories | partial | [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md) | An edit in a note or before a page's notes re-makes that page's inspection and serialization; an added line replays later plans; no capacity claim |
| Spanning paragraphs | partial | [PUBLISHING](PUBLISHING.md#paragraph-flow) | A story with a `span` paragraph recomputes its whole layout each edit; unmeasured, no capacity claim |
| Shared value invalidation | partial | [PUBLISHING](PUBLISHING.md#what-a-shared-value-invalidates) | A value read by a style, shape, artwork, paper size, library bytes or face set recomputes every story |
| Large documents | partial | [EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md) "Capacity in the running editor" | whole-document duplication is the limit: open, idle and edit memory and time grow with the whole document |
| No artificial limits | partial | [DEVELOPMENT](DEVELOPMENT.md) "No artificial limits" | left: SVG reader's 16,384 elements, 4 KiB attributes (`3118`); kept: raster 65,536 a side and 2^20 effect dash cuts as work bounds (`3133`), 32-bit indexes, depth bounds |
| Paragraph search cost | partial | [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md) "Window of lines" | no search allowance; width retirement or the window of lines bounds every pass; long protruded paragraphs and hyphenated justified text cost the most |
| Unequal measures | partial | [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md) "Window of lines" | placement states kept within the window of lines until the last measure change; a keystroke in a long paragraph crossing measures composes it again |
| Capacity witnesses | works | [EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md) "Capacity" | `flow_capacity`, `report_capacity`, `wrap_capacity`, `editor_capacity_browser` on both routes and browsers; compile lays out 1,000 pages and 1,543-page flows |
| Wasm route capacity | partial | [EDITOR_APP](EDITOR_APP.md) "Browser-owned execution" | no fixed heap cap; the 32-bit 4 GiB heap is the platform width; the report on this route is not remeasured |
| Native program speed | works | [EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md) "Native builds" | the documented editor and product build is Clang Release of the programs alone with ThinLTO; the `product` and macOS lanes build it and require byte-identical example PDFs; GCC builds, every test tree and the hosted server's build link without it |
| App load budget | works | [EDITOR_APP](EDITOR_APP.md#loading) | none |

## Validation

Lanes and commands are in [VALIDATION](VALIDATION.md); the full release matrix is required before accepting production C.

| Capability | State | Contract | Pending, refused or broken |
| --- | --- | --- | --- |
| Native lanes | works | [VALIDATION](VALIDATION.md) "Production-C acceptance" | GCC and Clang lanes with `paragraph_tracking_work`; `libraries`; `luajit-native`; none |
| Sanitizers | works | [VALIDATION](VALIDATION.md) "Production-C acceptance" | Clang ASan/UBSan/leak lane, with the PNG provider so it holds `image_fuzz` and `raster_png`, and editor sanitizer, capacity and stress tests at reduced size ("Sanitizer sizes"): 36 min at `-j5`, longest test 5 min |
| Static analysis | partial | [VALIDATION](VALIDATION.md) "Commands" | clang-tidy (`tools/run-clang-tidy.sh`) and GCC `-fanalyzer` on changed units; `app/inspection_wasm.c` is outside the analyzers' compilation database |
| Wasm lanes | works | [VALIDATION](VALIDATION.md) "Application and Wasm" | Wasm build, Wasm ctest, Lua and value oracles in Wasm; `paragraph_tracking_work` can pass its 600 s timeout under `-j4` and passes alone |
| Repository checks | works | [VALIDATION](VALIDATION.md) "Commands" | `format`, `modules` (with the editor architecture ratchet and vendored digests), `check_docs`, `tsc`, `test_validation`, `git diff --check` |
| Release gate on hosted runners | works | [VALIDATION](VALIDATION.md) "CI mirror" | The full matrix with every listed journey and Linux aarch64 in the public mirror (`gate/**`), the hand-off scope on `agent/**`, chosen lanes by dispatch; macOS on Apple silicon and Windows x86-64 gating; local runs the fallback; desktop IME and timing stay local |
| Editor unit and component tests | works | [EDITOR_APP](EDITOR_APP.md#testing) | node:test units, component tests in both browsers, `editor_test_hooks.mjs` with the hook map, `editor_keyboard_browser.mjs` (proves the editor takes a key, not that a browser yields it) |
| Smoke and editor-browser lanes | works | [VALIDATION](VALIDATION.md) "Journey list" | Smoke in Chrome and Firefox; `editor-browser` runs the list's browser-engine lane: every journey's Wasm route, capacity on both routes, language packs, catalogue and fallback faces, word lists, release pruning, SDK hosts |
| Full acceptance journeys | works | [VALIDATION](VALIDATION.md) "Journey list" | one list, `tests/journeys.json`, checked by `modules`; navigation runs in Firefox, save controls in Chrome; unrun: responsiveness and typing feel (measurement; typing-feel budgets fail under the second machine's load), IME and view screenshots (manual) |
| Journey error evidence | works | [VALIDATION](VALIDATION.md) "Application and Wasm" | Chrome and Firefox record the same page, frame and worker errors (`editor_console_browser.mjs` the negative control); Chrome also records failed loads, which Firefox's log has not; service workers are unwatched in both |
| Acceptance documents | works | [EDITOR_GUIDE](EDITOR_GUIDE.md) "Extension authority" | `tests/acceptance_documents.mjs` drives compile, SDK and session on hand-written expectations; `editor_editorial_browser.mjs` on the native route, both browsers |
| Example PDF comparison | works | [VALIDATION](VALIDATION.md) | Bundled examples' PDF bytes compared with the previous build; differences must be explained |
| Responsiveness schedule | partial | [EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md) "Frozen schedule" | Frozen 24-cell schedule and capacity runs exist; not rerun on the current engine; harness's fixed waits stop below 550 pages; numbers depend on power state |
| Desktop IME | not built | [VALIDATION](VALIDATION.md) | IME journeys converted but unrun: needs fresh operator consent (`LITRYN_ALLOW_DESKTOP_IME=1`) |
| Unrun checks | not built | [VALIDATION](VALIDATION.md) | Real OS Save As pickers, browser UI zoom, other operating systems, a browser check of the public host, human usability, PDF/A or PDF/UA validation |

### Open defects

- `editor_local_browser` fails intermittently on Chrome at the `local-checkpoint` reload; cause unknown.
- Source completion: if the fresh schema query fails because source moved, its retry can reopen a list dismissed meanwhile.
- A reached unregistered command is located but its message reads "Selected Lua operation refused; inspect outcome".
- Strike, underline and overline rules write a global line, so a later page with rules changes when an earlier line is added.

## Simplifications and fixes

The decided simplifications, and the behaviour that fixes established and a user meets.

| Capability | State | Contract | Pending, refused or broken |
| --- | --- | --- | --- |
| Object coordinates | works | [LANGUAGE](LANGUAGE.md) §12 "Defaults and conflicts" | none; a frame past its bleed warns that its text is trimmed (4003) |
| Refusals name their value | works | [LANGUAGE](LANGUAGE.md) §12 "Errors and warnings" | a wrong kind, sign or range 3035, an em or percentage with nothing to resolve it 3034, options leaving an object no box 3369 (`object`); each says what its option takes, the editor's Problems row as `litryn compile` says it, from the worker |
| Worker launch | works | [EDITOR_GUIDE](EDITOR_GUIDE.md) | `litryn_editor_worker FAMILY REGULAR BOLD ITALIC BOLD_ITALIC [MATHS]` takes no option (exit 2); trust stays each document's; none |
| Typed composition and style records | works | [EDITOR_APP](EDITOR_APP.md) | numeric recipes are off the wire: `composition-record` and `style-create` take typed values; none |
| One paragraph objective | works | [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md) "Overflow-first selection" | every paragraph composes fit-first, the optimizer's one ranking; none |
| One composition cascade | works | [VALUE_MATRIX](VALUE_MATRIX.md), [LANGUAGE](LANGUAGE.md) §6 | `composer` (`paragraph`, `line`) is a composition field; every field inherits through the nearest enclosing `\block`, item, quote, cell or table, then the document; a table's indents place it in its measure |
| Story composer | works | [TEXT_COMPOSITION](TEXT_COMPOSITION.md) "Source scopes and checked edits" | writes the `\block` wrapping the story's text; refused for a frame's own text, a repeated copy, an unknown story |
| Lua-made block | works | [LANGUAGE](LANGUAGE.md) §9 | `doc.block` holds block text as `\block` does; a made heading is its own paragraph scope; forwarded text in it has no paragraph controls |
| Paragraph controls on elements | works | [TEXT_COMPOSITION](TEXT_COMPOSITION.md) "Source scopes and checked edits" | a heading, item, caption or cell takes its own composition and `style:`; a bare cell gains `\cell(…)`. Refused: several paragraphs in one item or cell, script-made items and cells round forwarded text |
| Table rows and cells | works | [LANGUAGE](LANGUAGE.md) "Tables" | line endings in a row are trivia; a cell's options are its paragraphs'; a blank line in a row and `box-width` on a cell are located problems |
| One problem catalogue | works | [EDITOR_APP](EDITOR_APP.md#protocol), [DEVELOPMENT](DEVELOPMENT.md) | `protocol/problems.txt`, generated for C and TS, checked by `modules`; every text names its remedy; every graph refusal names its code at its bytes; an included file's warnings stand at its `\include`. Outside it: `litryn compile`'s file, font and flag messages |
| Editing route | works | [EDITING](EDITING.md#planners-and-admission) | every edit plans through the session's scoped planners; no separate editor view, caret or action layer |
| Blocks end their paragraph | works | [LANGUAGE](LANGUAGE.md) "Blocks inside a paragraph" | no line-based refusal: a heading, `\block`, `\contents` or `\endnotes` needs no blank line beside it, and Insert commands write it on a line of its own; only one inside a formatting command is refused at the command (3318, 3320) |
| Blank line in inline bodies | works | [FRONTEND](FRONTEND.md) "Unclosed inline bodies" | an inline body (wrappers, spans, `\nobreak`, `\link`, `\heading`, captions, scripts) ends before its paragraph's blank line: one not closed by then is incomplete, its closer missing there; in a literal group a blank line is a space |
| Enter and joins in scopes | works | [EDITING](EDITING.md#enter) | Enter splits a scope (`\nobreak{…}` too), reopening its header, and a paragraph in a `\block` or `\quote`, keeping its style; Backspace rejoins halves and joins across a `\quote`'s or `\block`'s edge; Enter then Backspace gives the bytes back; Enter splits a `\link`, ends a caption's figure. Refused: a header with a comment |
| Strong, Emphasis, Strike, Underline over styled text | works | [EDITING](EDITING.md#formatting) | across paragraphs, a heading's too, each its own scope, one Undo step; merges with a scope of its kind beside it; the mark as the text shows it: on wraps text without it, off writes `\format(font-weight: 400)`; off over a scope's edge splits it, a `\link`'s part written over |
| Link text and emptied wrappers | works | [EDITING](EDITING.md#inside-fixed-formatting) | link text edits as `\strong`'s; deleting all of a wrapper's or link's text deletes it (typing over keeps it); emptying a `\block`'s text with no wrapper refuses |
| Enter in a heading or item | partial | [EDITING](EDITING.md#enter-in-a-heading-or-a-list-item) | as in Word, a heading splits in two, and at its end, or a caption's, gives a paragraph; text on its next or previous line splits apart; an empty item ends the list. Refused: a rest starting at a mark or field; a selection ending at a scope edge; typing over a mark or object |
| Backspace and Delete at an item or heading | works | [EDITING](EDITING.md#enter-in-a-heading-or-a-list-item) | Backspace at an item's start makes it a paragraph, a second joins it; at a heading's start a split heading rejoins, others become paragraphs; Delete before a heading or list takes its text; an emptied item stays, an emptied heading or block goes, an emptied caption stays `\caption{}` |
| Fields as inline objects | works | [EDITING](EDITING.md#stops) | a note's mark, `\ref`, `\page-number`, `\page-count`: a stop at each end, none inside; Backspace or Delete removes one (a note with its body); typing after a bare one writes `{}` |
| Comment lines in text | works | [EDITING](EDITING.md#comment-lines-in-text) "Comment lines in text" | no barrier: edits move words, never the comment's bytes; a selection ending inside a comment's line refuses |
| Graphemes | works | [OUTPUT](OUTPUT.md) "Graphemes of several cells" | stops only at displayed grapheme boundaries; a grapheme across two texts is one caret unit; one across a text and a `\verb`, reference or mark refuses the keys |
| Typing in a literal body | works | [EDITING](EDITING.md) | typing on the page in a brace-literal body (`\verb`, `\verbatim`) edits its payload; one whose braces stop balancing becomes a literal group `[[…]]` |
| Keys in a paragraph holding a `\verb` | works | [EDITING](EDITING.md#stops) | a `\verb` is one atom of its paragraph, as a note's mark is: Enter, Backspace and Delete elsewhere in the paragraph edit as in any other |
| Arrow keys | works | [EDITING](EDITING.md#keyboard-navigation) "Keyboard navigation" | reading order through columns, lanes and bands; lines with no cell (list markers) are crossed. Limits: one-line both-sides wraps step by stretch; one-line lanes of unequal height may merge |
| Typing and Undo | works | [EDITOR_APP](EDITOR_APP.md) "Typing and Undo" | one Undo step per typed word, whatever the batching; typing over a selection is one step; a held Backspace or Delete is one step |
| Undo and Redo of an object | works | [EDITOR_APP](EDITOR_APP.md) "Undo and Redo of an object" | Undo and Redo of an object's step select the object whose source holds the restored interval, by its owner in the next publication, and scroll the page view to it; a step removing its object selects nothing |
| Undo and Redo caret | works | [EDITING](EDITING.md#undo-and-redo) | the page's caret at the restored text's end, in view; a setting's Undo, whose end has no stop, keeps the page's selection; the keyboard stays where the press was, both views at the same place; none |
| One keyboard owner | works | [EDITOR_APP](EDITOR_APP.md#one-keyboard-owner) | caret keys carried with typing while an edit lands; proven under touch and mobile emulation in Chrome and Firefox, not on a real phone |
| Trust press | works | [EDITOR_APP](EDITOR_APP.md) "History and scheduling" | held through a render; refused with a notice if the source changes meanwhile; `current` only once composed with the document's trust |
| Breaks, keeps and nested lists | works | [LANGUAGE](LANGUAGE.md) "Lists" | a break ends a `keep-with-next` chain; a break before an item is its marker's; an item may open with a nested `\list` |
| Underline skip-ink | works | [LANGUAGE](LANGUAGE.md) §8 | underlines and overlines cut round glyph ink; `skip: false` draws whole (Edit Style's Underline and Overline: Through descenders); a strike refuses `skip`; CJK runs and path text stay whole |
| Lua `text_stroke` | works | [LANGUAGE](LANGUAGE.md) §9 | `doc.format{text_stroke = …}` takes what `text-stroke:` takes; refusals as source's |
| Memory quota | works | [VALIDATION](VALIDATION.md) "Standalone compile" | the platform's available memory less headroom; `--memory SIZE`, `LITRYN_MEMORY`; an effect past it refuses at once (exit 6) |
| Broken fonts | works | [PUBLISHING](PUBLISHING.md#immutable-image-paint) | Open holds the file and each `\font` naming it is a problem whose text takes its list's next family, else Tinos (3028, 3250), as in `litryn compile` (exit 3); a supply in Dependencies refuses naming the file; an off-axis weight is 3251 |
| Book frame delete | works | [PUBLISHING](PUBLISHING.md#layers) | deletes the frame and its entry in another file's `through:` list in one transaction. Refused: a comment in that list (`comment`), another file's frame (`included`) |
| Library sessions and styles | works | [EDITOR_GUIDE](EDITOR_GUIDE.md) "House style: a shared library" | Open in Source edits a library in its own session; its styles are read-only in Styles. Limits: neither session's Undo survives Open in Source or Back |
| Page and canvas controls | works | [EDITOR_GUIDE](EDITOR_GUIDE.md) "Page settings" | Paper size (named) writes `size:` (refused beside `width:`/`height:`); dragging a fitted image moves its group; View draws baseline grid lines; a changed numbering drops id-less selections |

### Open defects

- At the root the scoped structure planner refuses a paragraph start in an empty file and after a paragraph at the Content's end (BODY); not yet decided.
- Edits in a 1 MiB single word refuse with `LITRYN_ERROR_LIMIT`.
- `numbered-prose-436` (about 50 pages) misses the caret median target on Wasm Firefox only.
- The editor's image digest path keys a PNG by 8 bytes of its digest, so two PNGs sharing that prefix collide.
