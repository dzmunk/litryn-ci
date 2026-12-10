# Product inventory

The whole public surface: what each piece is for, who owns it, how it behaves and what happens
to it. `tools/check_docs.py` derives the lists from their owners (`src/command_names.h`,
`src/root_declaration.h`, the field tables in `src/publishing.c` and `src/typography.c`,
[VALUE_MATRIX](VALUE_MATRIX.md), `cli/compile_command.c`, `apps/publishing/client.mjs`,
`tools/publish.mjs`, `apps/editor/host/project_profile.mjs`, `apps/editor/host/project.mjs`,
`apps/editor/src/index.html`) and fails when a name has no code span here.

**Classes.** *Document semantics* compose identically from source alone. An *authoring action*
writes ordinary source through a checked planner and leaves nothing behind. A *workspace
preference* stays outside the document. *Build or runtime configuration* selects providers,
resources and evidence, never meaning.

**Disposition.** Keep, Simplify, Merge, Move or Remove. `Keep, Cn` means retained today with an
[open candidate](#open-simplification-candidates) awaiting a decision. Everything removed is
under [Removed](#removed).

Each section answers shared columns once in its preamble; a row answers what differs.

## Source constructs

Shared answers. **Class:** document semantics. **Owner:** the native collector
(`src/publishing.c`) for declarations, `src/typography.c` for Content. **Grammar:** one fixed
grammar, registry-independent ([GRAMMAR](GRAMMAR.md)); [AUTHORING](AUTHORING.md) and
[LANGUAGE](LANGUAGE.md) own forms. **Failure:** a located refusal, with an explanation where the
current language has one to give; bytes stay exact, editable and saveable; compile exits 3 (language) or 4
(graph). **Headless:** the same collector and resolver on every host. **Evidence for admission
and values:** `tests/test_value_matrix.c` tries every kind against every property;
`tests/test_publishing.c` and `tests/test_document_config.c` own structure.

### Root declarations

Scope: the document. Phase: read without execution when the graph is built. A name is unique in
its namespace; forward references are allowed.

| Construct | Use case | Fields | Default, reset | Interactions | Editing | Disposition | Trace |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `\document` | Names the document's style (its type and composition) and its reading order, and gives every page producer its defaults | `style` (a declared style's name), `reading-order`, `size`, `width`, `height`, `margin`, `bleed`, `columns`, `gutter`, `decorations`, `layers`, `default-layer`, `non-printing`, `binding`, `first-page`, `title`, `author`, `description`, `keywords`, `numbering`, `cmyk-profile` (a project `.icc`/`.icm` file, embedded in the PDF), `slug` (Insets from the trim), `paper` (the paper's colour, previewed only) | Optional; absent means engine defaults; delete a field to inherit | Lowest authored supplier in the cascade; creates no object | Typography panel | Keep | `test_document_config.c`, every example |
| `\use` | Share styles, values, commands and fonts from a file | subject (the qualifier), `file`, `sha256` | Writable without `sha256`; depth one | Names reached only as `house.body`; live relationship | File → Dependencies, own scope | Keep | `test_library.c`, `library_hosts.mjs`, `examples/house-style` |
| `\include` | Splice a project file's producers, stories and declarations in place (books) | subject (the file) | Root only; depth one; each file once | Reading order, numbering and references continue; one namespace; each file its own Source | Source; File → Dependencies opens a file in its own session; a book's preview is read-only | Keep | `test_includes.c`, `editor_include_browser.mjs`, `examples/book` |
| `\style` | Named reusable presentation | subject (the name), `base`, and every text, paragraph and composition property flat | Absent field inherits through `base`, then story and document | Native roles `heading-N`, `verb`, `verbatim`, `caption`, `list-item`, `link`, `outline` | Styles dialog, checked | Keep | `field-notes.litryn`, `test_publishing.c` |
| `\font` | One face of a family, located and optionally pinned | subject (the family), `file`, `weight`, `italic`, `sha256` | `weight` 400 and `italic` false by default | A library's reach the document; a document declaring any uses declared faces alone | Dependencies, checked; Source | Keep | `mixed-publication`, `test_shared_values.c`, `project_closure.mjs` |
| `\let` | Name exact values for geometry and sizes, colours, outlines and lines | One binding per value: `\let(gutter: 4.5mm, margin: 0.75in, rust: (r: 180, g: 80, b: 40))`; `\tint(colour, amount:)`, `(gray:)`, `(c:, m:, y:, k:)`, `(l:, a:, b:)` and `(spot: "Name", fallback:)` as colours, `\linear-gradient`/`\radial-gradient` as gradients; a geometry call as an outline (below); a record whose first part is a line's, `(paint: ink, width: 0.25pt)`, as a line | None: a field reads it by name, and arithmetic can combine them | Qualified from a library; each read is an edge of the invalidation graph | Inspector shared values, checked; Source | Keep | `shared-values.litryn`, `test_shared_values.c` |
| `\command` | Declare a command: a signature read as data, a Lua body | subject (the name), `inputs`, `subject`, `takes`, `returns`; Lua in braces ([COMMANDS](COMMANDS.md#declarations)) | `takes: none`, `returns: inline`; an input with no default is required | The signature is the only one; the body runs after trust, inputs as locals | Source, completion | Keep | `test_command_manifest.c`, `test_commands.c`, `declared-commands.litryn` |
| `\page` | One fixed physical page with an ordered body | subject `id`, `size`, `width`, `height`, `margin` (one length, or a record of `top`, `right`, `bottom`, `left`, or with a binding `inside` and `outside`; the value matrix admits each edge as `margin.top`, `margin.right`, `margin.bottom`, `margin.left`), `bleed`, `decorations` | `id` required, and its paper (`size`, or `width` and `height`) unless `\document` gives one; `bleed` zero; margins and decorations from `\document`. Written alone in a paginate's text: placed after the page its position falls on, with the paginate's paper and decorations unless it gives its own | Declaration position is page order; a page in a paginate's text moves with it | Add page, Pages panel, Move, Decorations | Keep | `test_page_tree.c`, `fixed-page.litryn`, `layers.litryn` |
| `\spread` | Two or more pages shown together, and children across them | `arrange` (`row`, `column`, `free`; pages take `x` and `y` in `free`); its body: `\page` children and visual children | Two or more pages; `row` by default | Its pages are pages in page order; its other children paint over every page they reach | Layers lists them read-only on each page; Source | Keep | `test_page_tree.c`, `spread.litryn` |
| `\paginate` | Own a text and derive as many pages as it needs | subject `id`, `size`, `width`, `height`, `margin` (Insets), `bleed`, `gutter`, `columns`, `column-balance`, `decorations`; the braced text | `id` and the text required; what it does not say comes from `\document`, else 6in by 9in, 0.75in margins, one column, columns not balanced | Its id names its text; a frame naming that text refuses (3046); its text fills the page minus its margins; decorations paint on every page; `column-balance: true` evens its last page's columns | Edit pages (Balance columns); generated pages never written | Keep | `editor_flow_host.mjs`, `continuation.litryn`, `column-balance.litryn` |
| `\story` | Own a run of text | `id`, `through`, `body`, `composer`, `style` | `id` and `through` required; `body` is the braced Content, not a spellable field; empty body is valid | Runs through the frames `through:` names, in order, never on generated pages; `through: []` is reported unplaced | Canvas text, Source | Keep, C5 | `explicit_ownership.mjs`, every example |
| `\let` outline, drawn `\name(x:, y:, fill:)` | Reusable geometry: a clip boundary, an operand, or drawn where its name is written as a command | `\let(lens: \intersect{…})`: a geometry call, `\rectangle` or `\ellipse` (`width`, `height` required; `x`, `y` offset), `\path` (segments), a boolean; drawn with `x`, `y`, `fill`, `stroke`, `layer`, no body, no `id` (`#N`) | Paint and layer in an outline refuse (3016); an outline name is no built-in command's (3048) and no artwork's; non-zero fill | `clip: lens`, a boolean's body (`\lens(x:, y:)`), drawn by name; a library's stay its own; derived on every build | Rename (the name, its uses and clips), Convert to path, paint, move | Keep | `shapes.litryn`, `composition.litryn`, `test_composition.c` |
| `\artwork`, a use `\name(x:, y:){body}` | An ordered composition that paints only where used, and one placed use of it | `id`; a use: `x`, `y`, its body | drawn shapes, `\image`, `\group`, uses, `\frame(…){text}` repeated text, `{\body}` for a use's text | `mask:`, a figure's `\group(…){\name}`, a page's or paginate's `decorations:`; a cycle refuses; a built-in name refuses | Rename the artwork; a use has no id; a use's inputs in Layers | Keep | `test_composition.c`, `test_publication_locality.c`, `reusable-header.litryn` |
| `\lua` | Register commands, under explicit trust | Opaque chunk | Zero or one at the root; a second refuses | Never parsed for meaning; a library has its own | Source | Keep | `test_luajit.c`, `test_document_evaluate.c` |

### Ordered body children

Scope: the enclosing `\page`, `\artwork` or `\group` body. Sibling order is
the only paint order. Geometry is exact, in the parent's coordinates, no basis. Phase: graph. Budget: 16 group levels;
no node or body ceiling. Editing: Layers and the object inspectors, all checked.

| Construct | Use case | Fields | Default, reset | Interactions | Disposition | Trace |
| --- | --- | --- | --- | --- | --- | --- |
| `\frame` | Place a text region | `id`, `x`, `y`, `width`, `height` or `area`, `inset`, `gutter`, `columns`, `column-balance`, `vertical-align` (`top`, `center`, `bottom`, `justify`), `first-baseline` (`ascent`, `cap-height`, `x-height`, `leading` or a length), `grow` (`down`, `up`), `body`, `fill`, `stroke` (a box's line, or a record of its edges), `corner`, `wrap-ignore`, `shape` (a geometry call or a declared outline's name, in place of `width` and `height`), `along` (the same, text on that path) with `path-side` (`top`, `bottom`), `path-align` (`baseline`), `path-effect` (`rainbow`), `path-start`, `path-end` (lengths along the path) | `id`, and `x`, `y`, `width`, `height` or `area` (page, bleed or margins), required, except `height` on a rectangular frame holding its own text or ending its route, then derived from its text, `y` its top or with `grow: up` its bottom (3176 refuses `grow` with `shape`, `along`, `area` or `height`, an omitted `width`, columns and a wrap reaching it); `inset`, `gutter` zero; `columns` one, not balanced; `fill` and `stroke` none, `corner` square; wraps reach its text unless `wrap-ignore: true`; with `shape`, `x` and `y` place the outline's origin and its box is the outline's bounds, `width`, `height`, `area`, `corner`, `column-balance` and a stroke by edge refused (3134); with `along`, one line along the path from `path-start` (zero) to `path-end` (its length), its box the path's bounds, box and column options, other effects and alignments, a path option without `along` refused (3135) | Its own text, `\frame(…){text}`, or one story's `through:` list; no owner or two refuses; its own paint, behind its text, never reaches it; the frame inspector writes fill, stroke, stroke width, corner and each edge's paint and width | Keep | `test_page_tree.c`, `field-notes.litryn`, `boxes.litryn`, `text-on-a-path.litryn`, `test_composition.c`, `native_scene_checks.h`, `composition_pipeline_checks.h` |
| `\image` | Place the whole of a PNG, JPEG, TIFF or SVG, or one page of a PDF, named by its file, at its natural size or scaled | subject `file` (a project path), `sha256`, `x`, `y`, `width` or `height`, a PDF's `pdf-page` and `pdf-box`; no `id`: the image is `#N` | `file` written first; the natural size is a PNG's, JPEG's or TIFF's pixels at their stored ppi (72 without one), read from its header, or a PDF page's box as shown (`pdf-page` 1 and `pdf-box` crop by default) in points, or an SVG's width and height (CSS pixels, 1/96 in) or viewBox; one of `width`, `height` scales it in proportion, both refuse at the second (3013); fitting, alignment and cropping are its group's; images naming one path share its bytes, and a missing file, changed pin or unreadable header refuses at the image, a PDF page also for encryption, annotations, optional content, unembedded fonts and what the reader does not read (3097 to 3106), an SVG for scripts, references, embeds, effects, style sheets, animation, text and what it does not draw (3108 to 3118) | Repeats as a decoration; retains in an occurrence; a PDF page previews as its box and paints in PDF output; an SVG paints as native paint alike in both | Simplify | `test_png_header.c`, `test_jpeg.c`, `test_pdf.c`, `test_svg.c`, `test_image_fuzz.c`, `test_composition.c`, `composition.litryn`, `jpeg-images.litryn`, `png-forms.litryn`, `placed-pdf.litryn`, `placed-svg.litryn`, `editor_jpeg_browser.mjs`, `editor_placed_pdf_browser.mjs`, `editor_placed_svg_browser.mjs` |
| `\rectangle`, `\ellipse` | Draw a box, or the ellipse inscribed in it | `x`, `y`, `width`, `height` or `area`, `fill`, `stroke` (a line: a paint, a line's name, or a record of `paint`, `width`, `dash`, `cap`, `join`, `align`; on a rectangle also a record of its edges, `top`, `right`, `bottom`, `left`, each a line), `layer`, `overprint` (`none`, `fill`, `stroke`, `both`), a rectangle's `corner` (one length or a record of its corners), `wrap` (`none`, `bounds`, `outline`, `jump`, `jump-column`), `wrap-gap`, `wrap-side` (directly in a page's body); no `id` (`#N`) | The box required, or `area`; `fill` and `stroke` none; `overprint` none; `wrap` none, `wrap-side` largest, refused elsewhere (3119 to 3121); a stroke's width 1pt, solid, butt, mitred, centred; an edge not written is not stroked; corners square, each radius at most half the shorter side, and square with edges (3071) | As `\image`; a stroke paints over the fill, beneath it when aligned outside; edges in runs of alike neighbours, each along its own line; the inspector writes each stroke part, a rectangle's corner, each edge's paint and width, the fill as CMYK, `overprint`, `wrap` and `wrap-gap`; a wrap sets the text of the frames on its page around its box | Keep | `shapes.litryn`, `lines.litryn`, `boxes.litryn`, `text-wrap.litryn`, `test_publishing.c`, `test_composition.c`, `native_scene_checks.h`, `editor_wrap_browser.mjs` |
| `\line` | Draw a straight line | `x`, `y`, `to: (x:, y:)`, `stroke` (a line: every part but `align`, with arrowheads `start` and `end`), `layer`, `overprint` (`none` or `stroke`); no `id` | All required but `stroke`, which is the built-in black, 1pt; `to:` is in its own coordinates, from `x`, `y`; a zero `to:` refuses | As `\image`; Move writes `x`, `y` only; the inspector writes each stroke part | Keep | `shapes.litryn`, `lines.litryn`, `test_publishing.c`, `test_composition.c` |
| `\path` | Draw any outline from its segments | `x`, `y` (its segments' origin), `fill`, `stroke` (a line: every part but `offset`; `align` on closed outlines, outside only filled; `start` and `end` on open ends), `layer`, a body of segments; no `id` (`#N`) | A body drawing at least one segment; `x`, `y` zero; `fill` and `stroke` none; a stroke's width 1pt; at most 4,096 segments within 4096in of the origin | As `\image`; Move writes `x`, `y` only; bounds are its end and control points; as a value, an outline | Keep | `shapes.litryn`, `test_composition.c`, `native_scene_checks.h` |
| `\move`, `\to`, `\close` | A path's segments: start an outline, draw to a point (straight, or curved through `via: (x:, y:)`, passing it halfway), close it | `\move(x:, y:)`; `\to(x:, y:, via:)`; `\close` takes nothing | Only in a `\path` body (3066 elsewhere in a body); the first outline starts at the origin; a `\move` is followed by a `\to`; only a `\move` follows a `\close` | Outlines may stay open: a fill closes them, a stroke does not | Keep | `test_composition.c`, `shapes.litryn` |
| `\union`, `\intersect`, `\subtract` | Combine outlines: drawn with `\path`'s options, or as a value | `x`, `y`, `fill`, `stroke`, `layer` where drawn (`x`, `y` alone as a value); a body of at least two outlines: geometry calls and declared outlines written as commands; no `id` (`#N`) | `\subtract` is the first minus the others; at most 16 operands, depth 8, 4,096 result segments within 4096in; an empty result paints nothing and clips everything | Layers lists one as `Union`, `Intersect` or `Subtract`; Move writes `x`, `y` only | Keep | `shapes.litryn`, `test_composition.c`, `native_scene_checks.h` |
| `\group` | Own an ordered run of children, optionally composed as one | no `id` (`\group{…}`, `#N`), `x`, `y`, `rotation`, `skew`, `scale`, `origin`, `matrix`, `width`, `height`, `fit`, `content-align`, `arrange`, `columns`, `rows`, `gap`, `clip` (`bounds`, a geometry call or a declared outline's name), `mask`, `opacity`, `blend`, `shadow`, `glow`, `feather`; `layer` (a declared document layer) on a page's or artwork's top-level child of any kind | All absent is neutral: the identity, no paint record. An empty group paints and retains nothing | Fixed processing order; no style, namespace or reading-order meaning | Keep | `test_page_tree.c`, `test_composition.c` |
| `\frame` in an `\artwork` | Repeated text of an artwork, written in the frame | `id`, `x`, `y`, `width`, `height` or `area` (each decoration's page), `body`, `style` | `body` required, `style` optional; one id per text in an artwork | Each use's copy is read-only; a frame without text refuses | Keep | `decorations.litryn`, `test_page_tree.c` |

### Content vocabulary

Scope: the receiving Content. Phase: lowering checks shape and receiving context, then evaluation
resolves values; nothing runs at parse. Editing: authored bodies are DIRECT_STORY text; generated
parts are read-only. Basis: em is the receiving font size where a Length admits it. Declared
commands live here too: their bodies run only under trust and their inputs follow their own
[signatures](COMMANDS.md#declarations).

| Construct | Use case | Options | Default | Interactions | Disposition | Trace |
| --- | --- | --- | --- | --- | --- | --- |
| `\strong`, `\emph`, `\strike` | Native inline formatting | None | None | Bold, Italic, Strike buttons | Keep | `test_formatted_paragraph.h`, `editor-formatting.litryn` |
| `\tab` | A tab character: the text after it starts, ends or is centred at the next stop | None | `tab-stops` (lengths, or records of `at`, `align` and `leader`), then every `tab-size` (four spaces) | Spaces beside it merge into it; a stop's leader fills the gap with repeated text; typed in Source; right-to-left refused | Keep | `composition_pipeline_checks.h` (`tab_stops_place_text`, `tab_leaders_fill_gaps`), `tabs.litryn` |
| `\nobreak` | Text kept on one line; the non-breaking space | None | None | Body edits as a `\format` body; no break or automatic hyphen after its text | Keep | `test_linebreak.c`, `test_hyphenation.c` (`nobreak_runs`) |
| `\underline`, `\color` | One-property short forms of `\format` | `\color`: its colour record as subject; no other options | None | Body edits as a `\format` body | Keep | `test_document_evaluate.c` (`short_formats`) |
| `\format` | Inline text properties or a named text style | Text properties; a style name as subject | Inherits | Never changes structure; paragraph and composition properties refuse | Keep | `test_typography.c`, `literal-text.litryn` |
| `\quote` | Block quotation | `style` | Indent 0.25in | Paragraphs edit in place; `for: \quote`; PDF `BlockQuote` | Keep | `test_document_evaluate.c` (`quote_blocks`), `test_pdf_reading.h` |
| `\block` | Explicit paragraph scope, and the paragraph box of callouts and sidebars | `named`, `composition`, the paragraph box (`fill`, `stroke`, `corner`, `inset`, `box-width`) | Inherits; the box never inherits but encloses its paragraphs | Paragraph typography panel; Edit style's box controls | Keep | `paragraph-typography.litryn`, `callouts.litryn`, `test_document_evaluate.c` |
| `\heading` | Structural heading | subject (the id), `level`, `numbering`, `start`, `style`, `contents` | `level` 1, unnumbered, `contents` true | `for: \heading` styles, then the native heading look per property; outline, references | Keep | `test_semantic_vocabulary.c`, `headings.litryn` |
| `\verb`, `\verbatim` | Exact literal text, inline and block | One literal body (braced, read literally) or literal group; `style` its only option | Surrounding font; `verb`, `verbatim` styles | Paragraph edited in Source | Keep | `test_document_evaluate.c`, `literal-text.litryn` |
| `\( … \)`, `\equation` | Maths, in a line and displayed | The closed TeX notation (LANGUAGE "Maths"); `\equation`: subject (the id), `style`, `numbering`, `start` | The release's maths face unless `math-font` names a declared one; equations unnumbered, label `"({n})"` | Inline maths an atom on the page, notation edited in Source; Edit → Insert inline maths, Insert equation | Keep | `maths.litryn`, `test_math.c`, `test_pdf_reading.h` (`math_evidence`, `math_font_evidence`, `math_tagging_evidence`), `test_editor_session.c` (`maths_editing`) |
| `\link` | Link to an address or an id | subject `to`: an id or an address string; `style` | Required | Body directly editable; a PDF link annotation | Keep | `test_semantic_vocabulary.c`, `technical-article.litryn` |
| `\ref` | Generated label, number, title or page of an id; with a heading kind (`\ref(\heading(level: 1))`), the running head current on a page | subject `to` (an id, or `\heading` or `\heading(level: k)`), `show` (`label`, `number`, `title`, `page`); with a heading kind `which` (`first`, `last`) and `from` (a text owner) | `show` label, else the title; without `which`, the last heading on an earlier page | Missing target shows `[missing: name]` and blocks output; `show: page` settles in at most four compositions, else an error at the first unsettled one; a running head only in repeated text (refused in body text); Source toolbar Ref and Edit → Insert page reference…; Decorations → Insert running head | Keep | `test_semantic_vocabulary.c`, `test_publication_locality.c`, `running-heads.litryn`, `page-references.litryn` |
| `\page-number` | The label of the page it is set or painted on | None | None | In a text owner's own text it settles like a page reference | Keep | `test_semantic_vocabulary.c`, `test_publication_locality.c`, `field-notes.litryn`, `page-references.litryn` |
| `\page-count` | The label of the last page | None | None | In a text owner's own text it settles like a page reference; Decorations → Insert page count | Keep | `test_page_tree.c`, `page-numbers.litryn`, `running-heads.litryn` |
| `\list`, `\item` | Ordered and unordered lists | `kind` (`bulleted`, `numbered`), `start`, `numbering` | bulleted, 1, `{n}.`; eight levels | `for: \list(kind:, level:)` styles, `start-indent` | Keep | `test_semantic_vocabulary.c`, `technical-article.litryn` |
| `\figure`, `\caption` | Story-anchored captioned image or artwork | subject (the id), `numbering`, `start`; its body: one `\group(width:, height:, alt:, fit:, content-align:, clip: bounds){\image("file")}` or `\group(width:, height:, alt:){\name}` and at most one `\caption`, above or below as written | The picture's `width` and `height` required, `Figure {n}`; a bare `\image` picture refuses | Keep group; `caption` style | Keep; `examples/editorial-publication` (a caption above), `examples/composition` (artwork) | `test_semantic_vocabulary.c`, `placement_acceptance` |
| `\table`, `\row`, `\cell` | Tables, numbered by themselves, captioned with `\caption` | `\table`: subject (the id), `column-widths` (lengths, percentages, `fr`), `width`, `header-rows`, `footer-rows`, `cell-inset`, `fill`, `stroke`, `corner`, `row-rule`, `column-rule`, `header-style`, `align`, `alternate-fill`, `span`, `style`, `numbering`, `start`; `\row`: `fill`, `stroke`, `min-height`, `style`; `\cell`: `span`, `row-span`, `fill`, `stroke`, `corner`, `inset`, `vertical-align`, `rotation` (0, 90, 180 or 270 degrees; a quarter turn as deep as its widest line), `style`; cells separated by `|` in a row; `anchor` other than above refuses until its slice | `1fr` columns, the column's width, 2pt/4pt cell inset, `Table {n}` | Cells are story text, typed into in place; the table breaks between rows across columns, frames and pages, its header and footer rows repeated; Edit → Insert table… | Keep, T1 | `test_editor_session.c` (`table_editing`), `native_scene_checks.h` (`native_table_geometry`, `native_table_breaks`, `native_table_repeated`, `native_table_alternate`, `native_table_row_span`, `native_table_spanning`), `tables.litryn` |
| `\contents` | Generated contents from the headings, or a list of the tables | subject `of` (`\heading` or `\table`), `depth` (headings only), `page-numbers`, `style`; `\heading(contents: false)` | `\heading`, 6, `false` | `for: \contents` styles; page numbers settle, at an end stop unless a style sets `tab-stops` (with a leader in `page-references.litryn`); Outline → Insert contents, List of tables | Keep | `editor_outline_browser.mjs`, `editor_tables_browser.mjs`, `technical-article.litryn`, `tables.litryn` |
| `\endnote`, `\endnotes` | A note whose mark stands where it is written and whose text is set, after the same number, where `\endnotes` collects the endnotes of its own text written before it | `style`, `numbering`, `start`, `mark-style` on the note; `\endnotes` takes none and stands alone | `{n}`, counted in reading order apart from footnotes; an item's step | The mark is generated and read-only; the body is typed into and deleted where it is set, a range into or out of a body refused; `for: \endnote` styles; an endnote nothing collects is problem 2004; Edit → Insert endnote, Insert endnotes | Keep | `test_semantic_vocabulary.c` (`notes`), `test_document_evaluate.c` (`endnote_collection`), `test_editor_session.c` (`note_editing`), `test_publication_locality.c` (`endnotes_follow_edits`), `endnotes.litryn` |
| `\footnote` | A note set at the foot of the column holding its mark, carried to the next column's foot when it does not fit | As `\endnote` | `{n}`, its own counter; an item's step | The mark is generated and read-only; the body is typed into where it is set, as an endnote's; `for: \footnote` styles, `space-before` the gap over the notes and the paragraph box (`stroke`, `box-width`, `inset`) the rule; in balanced columns at the balanced foot; a table row's below the row's column, a lane part's below its column, a spanning paragraph's under its band; refused with a drop cap, break, table, lanes or span in its text (problem 3090); Edit → Insert footnote | Keep | `test_paragraph_optimizer.c` (`footnote_areas`), `test_pagination_integration.c` (`footnote_plans`), `test_editor_session.c` (`note_editing`), `test_publication_locality.c` (`footnotes_follow_edits`), `test_semantic_vocabulary.c` (`notes`), `editor_footnotes_browser.mjs`, `footnotes.litryn` |
| `\newline`, `\space`, `\blankline` | Forced break, exact space, persistent empty paragraph | `\space(kind)`: `thin`, `hair`, `em`, `en`, `figure` written first | None, the ordinary space | [WHITESPACE](WHITESPACE.md) | Keep | `test_hard_break.h`, `test_blankline.h` |

### Lexical forms

| Form | Use case | Failure | Disposition | Trace |
| --- | --- | --- | --- | --- |
| `--` comments | In code anywhere on a line; in text only a line beginning `-- `; mid-line `--` in text is prose; every comment ends with its line (no long comments) | `--[[` opens a line comment in code and is prose at a text line's start | Keep | `document_comments`, [GRAMMAR](GRAMMAR.md) |
| Literal group `[[...]]`, `[=[...]=]` | Opaque text at inputs and values | An unterminated group owns through EOF | Keep | `literal_groups`, `literal-text.litryn` |
| Escapes `\\`, `\{`, `\}`, `\--`; `\-` a discretionary hyphen | Punctuation in prose | Invalid prose escape, located | Keep | `lexical_forms` |
| Values: String, Boolean, Symbol, quantity, Ratio, record, sequence, Content | Shared value representations | Refused per property, no coercion | Keep | [QUANTITIES](QUANTITIES.md), `test_value_matrix.c` |

## Properties

[VALUE_MATRIX](VALUE_MATRIX.md) owns type, unit, range, inheritance chain, basis and refusal phase
for each row and is generated from its tests, so this table answers only use case, reset,
interactions and disposition. **Reset:** deleting the field inherits. **Editing:** the named
panel writes the field through a checked planner; an equal value is a deliberate local override.

| Properties | Use case | Interactions | Disposition | Trace |
| --- | --- | --- | --- | --- |
| `font-family`, `font-size`, `language`, `font-weight` (400, 700), `italic`, `underline` (a Boolean, or a line: a paint, a line's name, or a record of `paint`, `width`, `offset`), `overline`, `color`, `text-stroke` (a glyph outline stroke: `none`, a paint, a line's name, or a record of `paint`, `width`, `join`), `tracking` (fixed letter spacing, an em length), `math-font` (a declared family with a MATH table, for maths), and the OpenType `caps`, `figures`, `figure-spacing`, `ligatures`, `discretionary-ligatures`, `kerning`, `fractions`, `ordinals`, `swash`, `stylistic-sets` (`\style`, `\format`, `style` on `\document`, `\story`, an artwork's `\frame`) | Text appearance, letter spacing, language, maths' face and OpenType features | `strong`, `emphasis` duplicate `\strong`, `\emph` locally because a named style needs them | Keep | `typography-styles.litryn`, `tracking.litryn`, `maths.litryn`, `lines.litryn` |
| `leading`, `space-before`, `space-after`, `break-before`, `keep-with-next`, `orphans`, `widows` (`paragraph` record) | Paragraph spacing and pagination | Heading role defaults; keeps across frames | Keep | `publishing-keeps.litryn`, `test_editor_session.c` |
| `drop-cap`, `drop-cap-letters`, `drop-cap-style` (paragraph properties of a style) | A drop cap: the paragraph's first letters N lines deep at its start edge, lines 2 to N after them | Edit style's **Drop cap** field writes `drop-cap:`; letters and style are written in Source | Keep | `drop-caps.litryn`, `composition_pipeline_checks.h` (`drop_caps_set_lines`), `test_editor_session.c` (`drop_cap_editing`) |
| `first-line-style` (a paragraph property of a style) | A chapter opening's first line in small capitals or another text style, as composition breaks it | First-fit at the line's own measure, never at an automatic hyphen; the source holds no formatting; Edit style's **First line style** chooser | Keep | `first-line.litryn`, `composition_pipeline_checks.h` (`first_line_styles`), `test_paragraph_optimizer.c` (`first_line_breaks`), `test_editor_session.c` (`first_line_editing`) |
| `start-indent` | List depth and hanging marker; a paragraph narrowed at its start edge | Added to the enclosing item's; Edit style's **Start indent** field | Keep | `test_semantic_vocabulary.c`, `indents.litryn` |
| `first-indent`, `end-indent` (paragraph properties of a style) | A book's indented first lines, hanging indents, a pull quote narrowed from both sides | The first line alone, never before the start edge (refused where it stands); start and end follow the direction; a drop cap's paragraph takes no first indent; Edit style's **First-line indent** and **End indent** fields | Keep | `indents.litryn`, `composition_pipeline_checks.h` (`frame_line_indents`), `test_paragraph_optimizer.c` (`first_line_indents`), `test_editor_session.c` (`indent_editing`) |
| `split`, `split-gutter` (paragraph properties of a style) | A paragraph's lines in 2 to 16 lanes of one width side by side in its column, filled in order to the least height, the rest past a column's end split again in the next; a gutter of a length or em, 1 em by default | Edit style's **Split** and **Split gutter** fields write `split:` and `split-gutter:` | Keep | `split-paragraphs.litryn`, `test_paragraph_optimizer.c` (`split_lanes`), `native_scene_checks.h` (`native_split_lanes`), `test_publication_locality.c` (`split_lanes_follow_edits`), `editor_split_browser.mjs` |
| `span` (paragraph property of a style) | A paragraph across `all` its frame's columns or 2 to 16 of them from the start edge, in a band of its own; the columns above it balanced, the text below going on in a new band; across the next frame's top when it does not fit | Edit style's **Span** field writes `span:` | Keep | `span.litryn`, `test_paragraph_optimizer.c` (`span_bands`), `test_pagination_integration.c` (`span_plans`), `native_scene_checks.h` (`native_span_bands`), `test_publication_locality.c` (`span_bands_follow_edits`), `editor_span_browser.mjs` |
| `baseline-grid`, `baseline-grid-start` (`\document`), `baseline-grid-align` (paragraph property of a style) | Grid lines down every frame from its columns' top, an aligned paragraph's baselines on them, columns level across the gutter | Document typography's **Baseline grid** and **Grid start** fields write the document's; Edit style's **Align to baseline grid** writes `baseline-grid-align:` | Keep | `baseline-grid.litryn`, `test_paragraph_optimizer.c` (`grid_lines`), `test_pagination_integration.c` (`grid_plans`), `native_scene_checks.h` (`native_baseline_grid`), `test_publication_locality.c` (`grid_follows_edits`), `editor_baseline_grid_browser.mjs` |
| `marker`, `marker-gap` (paragraph properties of a list, an item or a style) | A bulleted item's marker in place of its bullet, and the gap from a marker to its item's text | Outline's **Marker** and **Marker gap (pt)** write them on the `\list` at the Source caret | Keep, G2d | `styles.litryn`, `counters.litryn`, `test_semantic_vocabulary.c` (`counters`), `editor_headings.mjs`, `editor_typography_browser.mjs` |
| `fill`, `stroke`, `stroke.top`, `corner`, `inset`, `inset.top`, `box-width` on a paragraph | The paragraph box: callouts, sidebars and paragraph rules in flowing text | A style's or a `\block`'s own, never inherited; a block's box encloses its paragraphs, adjacent equal boxes share one; left and right insets narrow the lines and key the plan, top and bottom are space inside the box; `box-width` sets the box only; open where it breaks; edges run along rounded corners | Keep | `callouts.litryn`, `test_document_evaluate.c`, `native_scene_checks.h` |
| `composer` (`paragraph` record, `\story`) | Paragraph or line composition, honored in editing and output | Lives outside `composition`, a separate cascade | Keep, C5 | `field-notes.litryn` |
| `align`, `hyphenate` | Rag or justify; automatic hyphens | `hyphenate` needs language data | Keep | 21 and 10 examples |
| `objective` | Fit-first or classic score-only selection | `score-only` needs Justify, may set overfull lines and retains every edge | Keep, C2 | `editor-fit-comparison.litryn`, frozen objective fixtures |
| `word-spacing`, `word-spacing.min`, `word-spacing.desired`, `word-spacing.max` | Every space's desired width and how far a justified one may flex | Whole percents; min ≤ desired ≤ max | Keep | 8 examples |
| `glyph-scaling`, `glyph-scaling.min`, `glyph-scaling.desired`, `glyph-scaling.max`, `letter-spacing`, `letter-spacing.min`, `letter-spacing.desired`, `letter-spacing.max` | Glyph scaling and residual letter spacing in a justified line; desired letter spacing on every line | Min and max inert unless justified; each part inherited separately; min ≤ desired ≤ max; desired glyph scaling only 100%; letter spacing a share of the face's own space | Keep | `editor-microspacing.litryn`, `desired-spacing.litryn`, `editor-archive.litryn`, `editor-book.litryn`, `editor-prose-100.litryn` |
| `protrusion` | Optical margins | Forces complete traversal | Keep | `editor-optical.litryn` |
| `scoring`, `scoring.line-penalty`, `scoring.auto-hyphen-penalty` | Discourage more lines or hyphens under paragraph composition | Part of plan identity | Keep | `editor-scoring.litryn`, `typography-styles.litryn` |
| `width`, `height`, `x`, `y` | Object and page geometry | Native geometry validated whole | Keep | `test_value_matrix.c` |
| `bleed` on `\page` | Output bleed box, Insets merged by edge with its paginate's and the document's | Paints nothing itself; Edit pages writes a paginate's edge | Keep | `field-notes.litryn`, `page-settings.litryn` |
| `slug`, `paper` on `\document` | The slug beyond the trim (the media reaches the farther of it and the bleed); the paper's colour, painted only under the editor's preview pages | Edit pages writes either; output never paints the paper | Keep | `page-settings.litryn`, `native_scene_checks.h` (`native_page_box`) |
| `inset`, `gutter`, `columns`, `margin` | Region subdivision | A paginate's text area is its page inset by its margins | Keep | `field-notes.litryn` |
| `column-balance` (frame and paginate) | The frame holding a text's last line, nothing overset, sets its columns to the least even height holding its lines, keeps honoured, lines never re-broken | Frame **Balance columns** with Apply columns; Edit pages **Balance columns** | Keep | `column-balance.litryn`, `test_paragraph_optimizer.c` (`column_balance`), `test_editor_session.c` (`frame_column_balance`) |
| `fill`, `fill.r`, `fill.c`, `fill.l`, `overprint`, `stroke`, `stroke.width`, `stroke.cap`, `stroke.join`, `stroke.align`, `stroke.end`, `to`, `to.x` | A drawn shape's or a frame's paint and its stroke's line (also `dash` and `start`), what overprints, and a line's end, `to:` in its own coordinates | Any colour, painted in its own space in PDF and previewed in sRGB (LIVE_PUBLISHING, Print colour); a stroke is a paint, a line's name or a line record merged by part with the default line (1pt, solid, butt, mitred, centred, no heads), a line's black unless written | Keep | `shapes.litryn`, `lines.litryn`, `layers.litryn`, `boxes.litryn`, `print-colour.litryn` |
| `corner`, `corner.top-left` | A rectangle's or a frame's rounded corners, drawn or as an outline | One length or a record of the four corners merged by part with zero; each radius at most half the shorter side; problem 3070 | Keep | `boxes.litryn`, `test_composition.c` |
| `stroke.top`, `stroke.bottom` | A rectangle's or a frame's stroke by edge | A record of `top`, `right`, `bottom` and `left`, each a box's line merged by part with the default line, an edge not written not stroked; along rounded corners' arcs; mixing edges with a line's parts, an unknown or repeated edge, problem 3071 | Keep | `boxes.litryn`, `lines.litryn`, `test_composition.c`, `native_scene_checks.h` |
| `via`, `via.x` | A path segment's `\to` through a point, curving to pass it halfway | Its control point, 2 `via` − (start + end) / 2, within 4096in of the path's origin | Keep | `shapes.litryn`, `test_composition.c` |
| `x`, `y`, `rotation`, `skew`, `scale`, `origin` | A group's map from its children's coordinates to its parent's | Processing order fixed; `origin` is authored, never selection bounds | Keep | `test_composition.c`, `composition.litryn` |
| `width`, `height`, `fit`, `content-align` | A group's box, and its children's bounds scaled into it before its clip and transform | Both lengths or neither; `fit` needs the box, `content-align` the fit; exact, materialized once | Keep | `test_composition.c`, `test_composition_output.c` |
| `clip`, `mask`, `opacity` | Restrict, modulate and composite a finished group | Multiply one layer's alpha; opacity is never given to children | Keep | `test_composition.c`, `composition.litryn` |
| `blend` | How a finished, transformed group composites into what lies beneath it | One of the sixteen modes PDF and CSS share; SVG `mix-blend-mode`, PDF `/BM` in a transparency group on an RGB page group with white paper; a clipped group isolates in both; problem 3095 | Keep | `test_composition.c`, `native_scene_checks.h`, `blend-modes.litryn` |
| `arrange`, `columns`, `rows`, `gap` | Place a group's children one after another in a row, a column or a grid, first in processing order | Cells from (0, 0), columns as wide as their widest and rows as tall as their tallest child, `gap` apart, each child by `content-align`; its own x and y cancelled, exact, materialized once; problem 3185 | Keep | `test_composition.c`, `test_editor_session.c`, `composition.litryn` |
| `shadow`, `glow`, `feather` | A group's blurred shadow and glow, beneath it, after its transform, and its feathered edge | A paint or a record merged by part over the defaults; one integer raster in core (`effect_raster.c`), a PNG in SVG and RGB with a grey soft mask in PDF, the same alpha; `blur: 0` as vector, the content again in the paint; strokes stroked in the raster; a transparent PNG by its alpha; frames' text by its glyphs' outlines; each occurrence in an artwork or under a turned or scaled parent in page space; filled shapes, opaque images and groups of them; problems 3128 to 3133 | Keep | `test_effect_raster.c`, `test_composition.c`, `native_scene_checks.h`, `shadows-and-glows.litryn` |
| `non-printing` on `\document` | Layers whose content lays out but is not output: not painted in PDF, SVG or facts, not tagged, no reference target, not read | Declared layers, each once; a story's frames all printing or all not | Keep | `test_composition.c`, `test_composition_output.c`, `non-printing.litryn` |
| `id`, `through`, `parent`, `paginate`, `number`, `before`, `base`, `style`, `composition`, `paragraph`, `body`, `reading-order` | Identity and relationships, never appearance | Rename updates `through`, `before`; Rename id updates `to` | Keep | `test_publishing.c`, `test_page_tree.c` |
| `level`, `label`, `numbered`, `ordered`, `start`, `url`, `to`, `show`, `levels`, `alt` | Vocabulary semantics | A label is one document-wide namespace | Keep | `test_semantic_vocabulary.c` |
| `library`, `path`, `sha256` | Dependency identity | Pin refuses different bytes | Keep | `test_library.c` |

## SDK operations

Shared answers. **Class:** experimental API for checked automation, version 1
([PUBLISHING_SDK](PUBLISHING_SDK.md)). **Owner:** `apps/publishing/client.mjs` over the native
session; no second model. **Type:** exact JSON shape, unknown fields refuse. **Scope:** one open
document at the expected `{document,revision,sequence}`. **Phase:** native planners at request
time; output is not composed until asked. **Failure:** a stale revision or refusal changes
nothing; `result.status` reports it. **Headless:** native and browser adapters are equal.

| Operation | Use case | Interactions | Disposition | Trace |
| --- | --- | --- | --- | --- |
| `createNativePublishing`, `createBrowserPublishing`, `nextCommand`, `close` | Own a session; compute the next expectation | Explicit fonts and assets; no system discovery | Keep | `publishing_sdk.mjs`, `publishing_sdk_browser.mjs` |
| `snapshot`, `graph`, `typography`, `selection` | Observe; `selection` proves a source range | Observations grant no edit | Keep | `publishing_sdk.mjs` |
| `openSource`, `openProject`, `saveProject` | Exact bytes in and out | Open is untrusted, history empty; `openProject` is operation 86, one transaction with its files, and a refusal names `refusedFile` | Keep | `publishing_sdk.mjs`, `editor_project`, `editor_publishing_host` |
| `mutate` with `source`, `undo`, `redo`, `trust` | Edit source, replay journal, grant trust | A batch cannot hold `trust` | Keep | `publishing_batch.mjs`, `publishing_sdk_browser.mjs` |
| `compose`, `facts`, `preflight`, `proof` | Publication, canonical facts, checks, PDF or SVG | Same route as `litryn compile` | Keep | `composition_hosts`, `publishing_sdk.mjs` |
| `value-set`, `value-fix`, `font-add`, `frame-geometry`, `frame-properties`, `frame-thread`, `frame-fit`, `page-create`, `page-order`, `owner-decorations`, `story-style`, `story-composer`, `graphic-edit`, `image-edit`, `paragraph-style` | One checked source edit each | Same planners as the GUI | Keep | `publishing_batch.mjs`, `editor_publishing_host.mjs`, `editor_fit_host.mjs`, `editor_flow_host.mjs` |
| `page-tree` | Reorder, Group, Ungroup, Reparent, Rename, Move, Delete | Operation 77; reports `treeRefusal` | Keep | `page_tree_hosts.mjs` |
| `style-composition`, `paragraph-composition` | Set one composition property on a style or paragraph | `field` is the property's value-matrix path; a limit's `value` is its exact source Ratio or em Length | Keep | `publishing_typography.mjs`, `typography_journey.mjs` |
| `style-preset` | Create a style from recipe 0 to 2 | Writes values; no identity survives | Keep, C8 | `publishing_typography.mjs` |
| `frame-create`, `frame-auto` | Insert a frame with a given or a generated id | Same planner | Keep, C7 | `publishing_batch.mjs` |
| `reveal` | Batch-only: proved target of a source range | Composes, records no history | Keep | `publishing_batch.mjs` |

### Automation host and project tool

Build or runtime configuration; nothing here supplies document meaning.

| Item | Use case | Failure | Disposition | Trace |
| --- | --- | --- | --- | --- |
| `tools/publish.mjs`: `--worker`, `--assets`, `--fonts`, `--input`, `--output`, `--batch`, `--evaluate` | Checked batch edits and an evidence directory | Output must be new; unknown option throws | Keep | `publishing_batch.mjs` |
| `tools/project.mjs`: `pack`, `unpack`, `extract-source` | Project files on Linux; no evaluation | Refuses links, oversize and changed files | Keep | `editor_project`, `tools/project.mjs` |
| `tools/editor.mjs`: `--worker`, `--editor-assets`, `--inspection-assets`, `--font-regular`, `--font-bold`, `--font-italic`, `--font-bold-italic`, mandatory `--evaluate` | Launch the native editor | All required; unknown refuses | Keep, C10 | [EDITOR_QUICKSTART](EDITOR_QUICKSTART.md) |
| `tools/editor_browser.mjs` | Launch the browser-owned editor | HTTPS or loopback | Keep | `editor_browser_*` tests |

Record fields of those properties, in the [value matrix](VALUE_MATRIX.md): `translate.x`, `scale.x`, `origin.x`, `align.x`, `matrix.a`.

## Compile flags and rendering entry points

`litryn compile` is the one standalone publisher (`cli/compile_command.c` over
`cli/publication_compile`). **Class:** build or runtime configuration. **Scope:** one process.
**Phase:** before anything is read. **Headless:** it is the headless route. **Failure:** usage
exit 2, an identity or file refusal exit 5.

| Flag | Use case | Type, default | Interactions | Disposition | Trace |
| --- | --- | --- | --- | --- | --- |
| `-o` | Output file | Path; optional with `--check` | Must not name an input | Keep | `compile_refusals.mjs` |
| `--format` | `pdf`, `svg` or `facts` | From the extension | svg needs one page | Keep | `compile_refusals.mjs` |
| `--pdf-standard` | `x4`: write PDF/X-4 (LIVE_PUBLISHING "PDF/X-4"), dated by `SOURCE_DATE_EPOCH` or now | The ordinary PDF | Needs PDF output; any other value is a usage error; what X-4 cannot take refuses, located (3225 to 3233, exit 7); an ICC profile of version 4.3 or 4.4 is written with a located warning (4020, exit 0) | Keep | `litryn.pdfx_output` |
| `--font-dir` | The Tinos faces for a document declaring no `\font` | Directory; needed only by such a document outside a project | Never discovers system fonts | Keep | `compile_refusals.mjs` |
| `--math-font` | The release's maths face, added after a document's faces when it holds maths | An OpenType MATH font file (`tests/fonts/stix-two-math/STIXTwoMath-Regular.otf`) | Without it maths is refused where it stands (3153), unless its `math-font` names a declared face | Keep | `test_pdf_reading.h` (`math_evidence`), `litryn.compile_example_maths` |
| `--library-root` | Where `\use` paths resolve | Input's directory | No leaving it, no symbolic links | Keep | `library_hosts.mjs` |
| `--evaluate` | Authorize Lua | Off | No file can grant it | Keep | `compile_refusals.mjs` |
| `--check` | Compose and preflight only | Off | Empty source reports zero pages | Keep | `compile_refusals.mjs` |
| `--json` | Machine-readable report | Off | Includes identities | Keep | `compile_refusals.mjs` |
| `--explain` | Why here, and who supplied each value | Off | Reads what composition recorded | Keep | `compile_refusals.mjs` |
| `--release` | Choose the release whose bundled data composes (LANGUAGE_12 §7) | `2026.1`, the one this build carries and its default | An unknown release refuses (2); a default-family or maths file not the release's bytes refuses (5) | Keep | `compile_refusals.mjs` |
| `--expect-language`, `--expect-layout`, `--expect-resources`, `--expect-build`, `--require-exact-proof` | Reproduce an exact proof | Warn on difference unless required | Source acceptance needs only language | Keep | `compile_refusals.mjs` |
| `--help` | Usage and exit classes | | | Keep | `compile_refusals.mjs` |

| Entry point | Purpose | Disposition | Trace |
| --- | --- | --- | --- |
| `litryn compile` | Final output, headless | Keep | [EDITOR_QUICKSTART](EDITOR_QUICKSTART.md#standalone-compile) |
| `litryn_publication_compile` in `cli/publication_compile.h` | The one composition route all hosts call | Keep | `composition_hosts` |
| `litryn_live_prepare` and the session proof | Interactive publication, same route plus reuse | Keep | `test_editor_session.c` |
| SDK `compose`, `proof`; `tools/publish.mjs` | Automation over the session | Keep | `publishing_sdk.mjs` |
| `litryn_editor_worker` | Native and Wasm session process; positional fonts, mandatory `--evaluate` | Keep, C10 | `cli/editor_worker.c` |
| `litryn_lex_dump`, `litryn_parse_dump`, inspection Wasm reader | Developer inspection, no output | Keep | `cli/lex_dump.c`, `cli/parse_dump.c`, `cli/inspection_wasm.c` |
| `litryn --version`, `litryn --help` | Identify the binary | Keep | `cli/main.c` |

**Runtime switches** are evidence controls, never document inputs: `LITRYN_NATIVE_PLAN_REUSE`,
`LITRYN_PUBLICATION_REUSE`, `LITRYN_SNAPSHOT_SEGMENTS`, `LITRYN_PUBLICATION_SEGMENTS`,
`LITRYN_PUBLICATION_UPDATE`, `LITRYN_OPTIMIZER_PROFILE`, `LITRYN_SERIALIZATION_PROFILE`
(Keep: the cache-off and cold controls), `LITRYN_ALLOW_DESKTOP_IME` (Keep: consent).

**Build options** are [DEVELOPMENT](DEVELOPMENT.md) and `cmake/Profiles.cmake`: `LITRYN_PROFILE`
selects named defaults over the `LITRYN_BUILD_*` switches. Keep: they express dependency
boundaries and refuse invalid combinations.

## Project and profile fields

A `.litryn-project` carries one document and its exact closure. **Class:** build or runtime
configuration. **Owner:** `apps/editor/host/project.mjs` and `project_profile.mjs`, read by
`cli/project_reader.c`. **Phase:** Open or compile, before composition. **Failure:** an
unsupported format or a digest difference refuses with exact source extraction still available;
nothing migrates. **Editing:** written only by Save or Download project; never a composition
input beyond the identities below. **Trace:** `editor_project`, `compile_refusals.mjs`.

| Field | Use case | Disposition |
| --- | --- | --- |
| Manifest `format`, `version` | Reject a foreign or older package | Keep |
| Manifest `source`, `profile`, `fonts`, `licenses`, `libraries`, `assets` | Name each entry by digest; a library or file keeps its project path | Keep |
| Profile `format`, `version` | Reject an unsupported profile | Keep |
| `language` `version` | Source language identity, the only one that refuses | Keep |
| `layout`: `profile`, `coordinates`, `rounding`, `defaults` | Layout semantics identity; a difference warns | Keep |
| `defaults`: `family`, `fontSize`, `language`, `fontStyle`, `fontWeight`, `minimumStrut`, `paragraph`, `flowBody`, `composition`, `images`, `color`, `orientation` | States engine defaults as data; compared, never read for meaning | Keep |
| `composition`: `objective`, `scoring`, `alignment`, `hyphenation`, `protrusion`, `wordSpacing`, `glyphScaling`, `letterSpacing` (each `min`, `desired`, `max`), `overrides` and `scoring`'s `linePenalty`, `autoHyphenPenalty` | Same; range parts are exact source values | Keep |
| `resources`: `fonts` (`role`, `sha256`, `face`, `instance`), `fontLicense`, `hyphenation`, `providers` (`harfbuzz`, `liang`, `png`), `evaluation` (`quantities`, `trust`, `ambientInputs`, `scripts`) | Resource identity; a difference warns | Keep |
| `build` `inputs` | Exact build identity for proof reproduction | Keep |

## GUI controls

The rule: a document setting writes source; an authoring action writes ordinary source through a
checked native planner; a workspace preference stays outside the document. Saved source compiles
identically with `litryn compile`, so no control may supply document meaning any other way.
`tests/editor_starters_browser.mjs` and `tests/editor_layers_browser.mjs` prove workspace rows
change neither source, publication nor paint. **Owner:** the class. **Failure:** a refusal states
its reason and changes nothing. **Headless:** source rows have SDK or source equivalents; workspace
rows have none and need none. Inspector controls are contextual; a Layers action has one Undo step.

| Control | DOM | Class | Disposition | Reason |
| --- | --- | --- | --- | --- |
| Document typography panel, default language | `typography`, `typography-source`, `composition-*`, `scoring-*`, `word-spacing-min`, `word-spacing-desired`, `word-spacing-max`, `letter-spacing-min`, `letter-spacing-desired`, `letter-spacing-max`, `glyph-scaling-min`, `glyph-scaling-max`, `objective`, `alignment`, `hyphenation`, `language`, `protrusion`, `word-spacing.min`, `word-spacing.desired`, `word-spacing.max`, `letter-spacing.min`, `letter-spacing.desired`, `letter-spacing.max`, `glyph-scaling.min`, `glyph-scaling.max`, `scoring.line-penalty`, `scoring.auto-hyphen-penalty`, `baseline-grid-form`, `baseline-grid`, `baseline-grid-start`, `baseline-grid-apply` | document semantics | Keep | Writes `\document` settings through source planners. The `data-setting` names are value-matrix paths. |
| Composition presets | `data-composition-preset` 0 to 4 | authoring action | Keep, C8 | Writes or removes a `composition` record; no identity stored. |
| Styles dialog: edit style, typography preferences | `styles-open`, `styles-close`, `text-styles-open`, `publishing-style`, `publishing-style-apply`, `publishing-style-selection`, `publishing-style-paragraph`, `publishing-style-element`, `publishing-declaration`, `publishing-declaration-*`, `publishing-style-box`, `publishing-style-box-*`, `style-preset-*`, `advanced-typography-*` | document semantics | Keep, C6 | Writes `\style` values (the **Drop cap**, **Split**, **Split gutter**, **Span** and **Align to baseline grid** fields among the paragraph fields, `drop-cap:` 1 to 10, `split:` 2 to 16, `split-gutter:` a length, `span:` `all` or 2 to 16, `baseline-grid-align:` a Boolean, and the **Start indent**, **First-line indent** and **End indent** lengths), the paragraph box's each one edit; shared by every reference, and says so. Applies a named style to a story, a selection, a paragraph or (`style:`) the heading, list or item at the source caret. |
| Paragraph typography, Local override, Inherit | `paragraph-style`, `paragraph-field-1`, `paragraph-field-2`, `paragraph-reset-1`, `paragraph-reset-2`, `paragraph-advanced` | document semantics | Keep | Writes `\block` and style references as a checked edit. |
| Bold, Italic, Strike | `bold`, `italic`, `strike` | document semantics | Keep | Writes `\strong`, `\emph`, `\strike`. |
| Edit → Superscript, Subscript | `superscript`, `subscript` | document semantics | Keep | Writes or removes a prose script, `^{…}` or `_{…}`; refused inside the other kind. |
| Page, paginate, frame, image and graphic properties | `publishing-x`, `publishing-y`, `publishing-width`, `publishing-height`, `publishing-inset`, `publishing-gutter`, `publishing-columns`, `publishing-column-balance`, `publishing-frame`, `publishing-frame-apply`, `publishing-frame-fill`, `publishing-frame-stroke`, `publishing-frame-stroke-width`, `publishing-frame-column-rule`, `publishing-frame-corner`, `publishing-frame-corner-which`, `publishing-frame-styled`, `publishing-frame-shape`, `publishing-frame-path-side`, `publishing-frame-path-align`, `publishing-frame-path-effect`, `publishing-frame-vertical-align`, `publishing-frame-first-baseline`, `publishing-frame-first-baseline-length`, `publishing-frame-edge`, `publishing-frame-edge-paint`, `publishing-frame-edge-width`, `publishing-page`, `publishing-after`, `publishing-new-id`, `publishing-frame-create`, `publishing-flow-*`, `publishing-image`, `publishing-image-*`, `publishing-graphic`, `publishing-graphic-*`, `frame-columns-apply`, `publishing-composer` | document semantics | Keep | Writes the owning declaration's values; retained fields and comments stay. |
| Decorations | `decorations-open`, `publishing-decorations-owner`, `publishing-decorations-artwork`, `publishing-decorations-add`, `publishing-decorations-remove`, `publishing-decorations-detach`, `publishing-decorations-frame`, `publishing-decorations-level`, `publishing-decorations-which`, `publishing-decorations-show`, `publishing-decorations-head`, `publishing-decorations-count` | document semantics | Keep | Writes a page's or paginate's `decorations:` list; decorations by page are edited in source. **Detach a copy** copies a designed page's last decoration into the page where it painted and removes it from the list (the page tree's `detach`). Into a decoration artwork's frame text, inserts a running head, `\ref(\heading(level: N), which:, show:)`, or `\page-count`, as one checked source edit. |
| Figure and label | `figure`, `figure-*`, `semantic-*` | document semantics | Keep | Inserts or edits a `\figure`, renames a label with its references; Why here reads composition. |
| Edit → Insert image in text | `inline-image` | document semantics | Keep | Writes `\image("file")` at the Source caret, the first file an image names, in its line at its natural size. |
| Edit → Insert artwork figure… | `artwork-figure` | document semantics | Keep | Writes `\figure(id){\name(alt: "")` and a caption after the caret's line, the first declared artwork written directly as the picture at its natural size. |
| Edit → Insert artwork in text | `inline-artwork` | document semantics | Keep | Writes `\name` at the Source caret, the first declared artwork, in its line at its natural size (`{}` ending the name before a name character or an opening bracket). |
| New, New from a starter file | `new`, `new-publication`, `close-new` | authoring action | Keep | Copies source bytes and the files its images name once; no relation remains. |
| Examples gallery | `examples`, `close-examples` | authoring action | Keep | Replaces the document through ordinary Open. |
| Draw frame, rectangle, ellipse, line; Place image; Add page | `tool-frame`, `tool-image`, `tool-rectangle`, `tool-ellipse`, `tool-line`, `place-image-file`, `pages-add`, `page-add` | authoring action | Keep | Inserts ordinary declarations through checked planners: `\rectangle(x:, y:, width:, height:, fill:)`, `\ellipse(…)` the same, `\line(x:, y:, to: (x:, y:), stroke:)`; a drawn shape and a placed image have no id. A placed image's drag writes `x`, `y` and `width`, the height following its proportions; a click writes its natural size. |
| Outline: numbering of headings of a level, or of figures | `semantic-numbering`, `semantic-numbering-format`, `semantic-numbering-apply` | authoring action | Keep | Writes `numbering:` into the `for:` style, or declares one, through a checked planner; one Undo step. |
| Shape swatches | `publishing-graphic-swatches` | authoring action | Keep | Writes a shape's whole `fill:`, or a line's stroke paint, as a named colour (a `\let` colour, a spot ink among them, black or white), adding it where none is written, through a checked planner; one Undo step; named gradients are swatches too, for a fill or a line's stroke. |
| Shape print colour | `publishing-graphic-c`, `publishing-graphic-m`, `publishing-graphic-y-ink`, `publishing-graphic-k`, `publishing-graphic-cmyk`, `publishing-graphic-overprint` | authoring action | Keep | **Use CMYK** writes the four shares as the whole `fill:`, or a line's stroke paint, `(c:, m:, y:, k:)`; **Overprint** writes `overprint:`, removing it for None; each one checked edit and one Undo step. |
| Pages: page numbering | `page-numbering-style`, `page-numbering-format`, `page-numbering-start`, `page-numbering-apply` | authoring action | Keep | Writes `numbering:` or `start:` on the chosen page's \page or paginate through a checked planner, one Undo step each. |
| Export: document identity | `document-title`, `document-author`, `document-description`, `document-keywords`, `document-identity-apply` | authoring action | Keep | Writes each changed field into `\document` through a checked planner, one Undo step each. |
| Export: colour profile | `document-cmyk-profile`, `document-cmyk-profile-choose`, `document-cmyk-profile-file` | authoring action | Keep | Supplies the chosen ICC file as `profiles/NAME` and writes `\document(cmyk-profile:)` through the identity planner, one Undo step; removing it is a Source edit. |
| Dependencies: add a font face | `dependency-font-file`, `dependency-font-family`, `dependency-font-face`, `dependency-font-add`, `font-families` | authoring action | Keep | Supplies the file and writes one `\font` through a checked planner. |
| Shared values: change a definition, fix one field | `relationships`, `relationship-prompt`, `relationship-prompt-text`, `relationship-fix`, `relationship-keep`, `relationship-object-heading`, `relationship-fields`, `shared-values`, `relationship-error` | authoring action | Keep | Native planners; a drag on a field reading a value asks first and writes nothing. |
| Object style | `object-style`, `object-style-apply`, `object-style-edit` | document semantics | Keep, G2b | Sets or clears the selected frame's, shape's, image's or group's own `style:` in its call, one Source change and one Undo step; Edit style opens the chosen style's declaration in Styles. |
| Duplicate, Delete | `object-duplicate`, `object-delete`, `publishing-frame-delete` | authoring action | Keep, C7 | Native planners; Delete is the page tree action; one Undo step each. A duplicated shape or image has no id. |
| Send to back, Bring to front | `object-back`, `object-front` | authoring action | Keep | The page tree's `front` and `back`: sibling-scoped moves, never out of a group. |
| Mask tool | `object-mask`, `object-mask-apply` | authoring action | Keep | The page tree's `mask`: the selected object paints through an artwork; its group takes `mask:` (a new `\group(mask:)` wraps a leaf no group holds alone); None takes it off. |
| Master page | `pages-master`, `pages-master-apply` | authoring action | Keep | The page tree's `page-copy`: another designed page's content and own `decorations:` copied once into the selected page, ids made unique, a story's frame joining its route. Nothing stays linked (LANGUAGE_12 §4). |
| Layers: Reveal, Forward, Backward, To front, To back, Group, Ungroup, Reparent, Rename, Move, Delete | `layers-reveal`, `layers-forward`, `layers-backward`, `layers-front`, `layers-back`, `layers-group`, `layers-ungroup`, `layers-reparent`, `layers-target`, `layers-rename`, `layers-name`, `layers-move`, `layers-dx`, `layers-dy`, `layers-delete` | authoring action | Keep | One checked page tree action, one Undo step; a refusal changes nothing. Group writes `\group{…}`; a group, image or drawn shape row reads `Group`, `Image file.png`, `Rectangle`, `Ellipse`, `Line`, `Path`, a drawn outline's name, `Union`, `Intersect` or `Subtract`, is addressed as `#N`, and has Rename disabled: only a frame is renamed here; a declared outline is renamed from its chip in Layers' sources. |
| Layers: group composition | `layers-group-matrix`, `layers-group-x`, `layers-group-y`, `layers-group-rotation`, `layers-group-skew`, `layers-group-scale-x`, `layers-group-scale-y`, `layers-group-origin-x`, `layers-group-origin-y`, `layers-group-width`, `layers-group-height`, `layers-group-fit`, `layers-group-content-align`, `layers-group-arrange`, `layers-group-columns`, `layers-group-rows`, `layers-group-gap`, `layers-group-clip`, `layers-group-mask`, `layers-group-opacity`, `layers-group-blend`, `layers-group-shadow-*`, `layers-group-glow-*` (on, paint, swatch, offset x and y, blur, opacity), `layers-group-feather` | document setting | Keep | One checked `page-tree` `set` per field, as `\group` properties; a shadow's or glow's part merged into its option. |
| Layers: text wrap | `layers-wrap`, `layers-wrap-gap`, `layers-wrap-side` | document setting | Keep | A group's wrap on a page (W2c): one checked `page-tree` `set` per field; none removes it with its gap and side, largest removes the side. |
| Layers: a use of an artwork | `layers-instance-scope`, `layers-instance-inputs` | one source edit per input (`use_input`) | Keep | Names the artwork it uses; edit the artwork or the use's body in Source. Each input of its artwork is a field: this use's value as written, the default as placeholder, empty removing it. |
| Crop tool | `tool-crop` | authoring action | Keep | One `image-edit` `crop`: the box of the group holding the image becomes the window, with `clip: bounds` and no fit, and the image's `x`, `y` and `width` place it there; an image no editable group holds is wrapped in a new id-less `\group` in the same edit. The image's file never changes. |
| Image Fit, Content align, Apply fit, Fit once | `publishing-image-fit`, `publishing-image-content-align`, `publishing-image-fit-apply`, `publishing-image-fit-once` | document semantics | Keep | `image-edit` `fit` writes the `fit` and `content-align` of the group holding the image (a new group whose box is the image's rectangle when it has no box), and `fit-once` writes a contain or cover fit as the image's own `x`, `y` and `width`, refusing as `no-fit` without one; the group's clip is edited in Layers. |
| Text in a rotated, scaled or overlapping frame | `publishing-canvas-reveal` | authoring action | Keep | States that frame's refusal and reveals the source; a translated frame edits visually. |
| Layers: Document layers, Non-printing | `document-layers`, one checkbox per layer | authoring action | Keep | Writes `\document(non-printing: [...])`, or removes it, as one checked edit and one Undo step; the preview still paints the layer, exports leave it out. |
| Layers: Hide, Isolate, Lock | `layers-isolate`; per-row Hide and Lock in `apps/editor/src/layers_panel.ts` | workspace preference | Keep | Tab-local presentation and hit testing keyed to identity; no source, export or capacity effect. |
| Thread order, Draw next frame | `publishing-order`, `publishing-frame-thread`, `thread-draw` | authoring action | Keep | Rewrites only the story's `through:` list. |
| Reorder pages | `publishing-page-order`, `publishing-page-earlier`, `publishing-page-later` | authoring action | Keep | Moves page and paginate records as units. |
| Fit frame to text, Extend to fit | `publishing-fit`, `publishing-extend` | authoring action | Keep | Measure once; plain `height`, or plain pages and frames; no constraint remains. |
| H1–H3, Code, List, Quote, Link, Ref, Contents, List of tables, List of figures; Edit → Insert page reference…, Insert tab, Insert discretionary hyphen, Insert table…, Turn table cell…, Insert footnote, Insert endnote, Insert endnotes, Insert inline maths, Insert equation | `heading-1`, `heading-2`, `heading-3`, `code`, `list`, `numbered-list`, `quote`, `link`, `reference`, `page-reference`, `tab`, `table`, `cell-rotation`, `discretionary-hyphen`, `footnote`, `endnote`, `endnotes`, `math`, `equation`, `contents`, `table-contents`, `figure-contents` | authoring action | Keep | Insert ordinary native commands into source, or turn a table cell's `rotation`. |
| Outline → List numbering, Marker, Marker gap | `list-numbering-form`, `list-numbering`, `list-numbering-format`, `list-numbering-format-label`, `list-numbering-apply`, `list-numbering-error`, `list-marker`, `list-marker-apply`, `list-marker-gap`, `list-marker-gap-apply` | document semantics | Keep, G2c, G2d | Sets or removes `numbering:` (a style's name or a format with `{n}`), `marker:` or `marker-gap:` on the `\list` whose header holds the Source caret, one Source change and one Undo step each. |
| Source pane | `source`, `show-source`, `reveal-source`, `reveal-document`, `semantic-goto` | authoring action | Keep | Edits the one source through the one journal. |
| Undo, Redo | `undo`, `redo` | authoring action | Keep | Replays the one reversible journal. |
| Dependencies | `dependencies`, `dependencies-close`, `dependency-cancel`, `dependency-file`, `dependency-text` | authoring action | Keep | Edits a library in its own scope, never the document's journal. |
| Writing, Design | `view-writing`, `view-design`, `writing`, `design` | workspace preference | Keep | Browser-local chrome only; same document, no product mode. |
| Source, Split, Document | `source`, `split`, `document` | workspace preference | Keep | Presentation of one session. |
| Zoom, Fit width | `zoom`, `fit` | workspace preference | Keep | Viewport scale. The select's Fit width option duplicates the button; harmless. |
| Pages panel, Properties panel, splitter | `pages-toggle`, `pages-close`, `publishing-toggle`, `publishing-close` | workspace preference | Keep | Layout of the workspace. |
| Canvas tool selection | `publishing-frame-tool`, `publishing-text-tool` | workspace preference | Keep | Chooses how a gesture is read, not what is written. |
| Generated source format (Readable, Compact) | `generated-source-format` | workspace preference | Keep | Spelling of newly generated declarations only; captured per transaction. |
| Baseline grid lines (View) | `view-baseline-grid` | screen-only overlay | Keep | Draws the document's baseline grid down every frame; no source, history, output or authority. |
| Show story, Show all pages | `publishing-story`, `publishing-select`, `publishing-canvas` | workspace preference | Keep | Reading focus; complete publication stays the proof route. |
| Trust this document | `trust` | workspace preference | Keep | Session execution consent, never saved and never granted by a document. |
| Local recovery | `recovery-enabled`, `recovery-refresh`, `recovery` | workspace preference | Keep | Browser-local copies of acknowledged source. |
| Document filename | `document-name` | workspace preference | Keep | Download name; no composition input. |
| Open, Download | `open`, `open-file`, `save`, `save-button`, `save-project`, `download`, `download-button`, `project-extract-source` | workspace preference | Keep | Exact bytes in and out. Download source appears twice in the File menu and toolbar. |
| Preflight, PDF and SVG proof, PDF/X-4, Export dialog | `export-open`, `export-close`, `publishing-preflight`, `publishing-proof-pdf`, `publishing-proof-pdfx`, `publishing-proof-svg`, `publishing-proof-page` | workspace preference | Keep | Read the current publication; change nothing. |
| Problems, Developer diagnostics, Find in source, Refresh declarations, About | `problems`, `problems-button`, `diagnostic-line`, `find`, `publishing-refresh`, `about`, `close-about` | workspace preference | Keep | Inspection only. |
| Session recovery | `render`, `reconnect`, `takeover` | workspace preference | Keep | Retry a render or reattach; no source effect. |

No control supplies document meaning from outside source. Snapping and guides have no control:
canvas guides are drawing feedback and store nothing. No GUI control is build configuration:
launch options and `litryn compile` flags own providers, profiles and fonts.

## Open simplification candidates

Retained behaviour with an identified alternative; none is implemented, so each still has its row
above. *Scrutinized by concrete use (bundled examples, tests, what a person would decide).* The
last column says why it is still open.

| # | Item | Why it may go | What would stay | Why it is open |
| --- | --- | --- | --- | --- |
| C2 | `objective: score-only` | Needs Justify, can choose overfull lines, keeps complete traversal and exhausts edges. Four bundled examples and the frozen objective fixtures use it, so its numerical evidence would move to an engine test. | `fit-first` only, and then no `objective` field. | A language decision: four examples and the frozen objective fixtures use it. |
| C5 | `composer` outside `composition` | One paragraph policy has its own record and chain, plus a `\story` shorthand that `style:` can already express. | `composer` in `composition`. | Moves a field between two cascades, so every style and example changes: not small. |
| C6 | Four forms editing one style's composition: Typography panel, Styles dialog declaration form, paragraph advanced, `advanced-typography-*` | All call one planner. Not a language change, a GUI reduction. | One contextual form per owner. | Needs one designed contextual form, not a deletion. |
| C7 | `frame-create` with `frame-auto`; five Delete buttons, all now the one `page-tree` action | Two creates differ only in who names the frame; the three inspector form buttons could leave once a selected object always backs the form. | One create with an optional id; `object-delete` and `layers-delete`. | A create-API merge across the session and SDK; the Delete routes are already one. |
| C8 | Numeric recipes in `style-preset` and `data-composition-preset` | SDK callers can write the values; a numeric ID is a small public encoding of a GUI convenience. Source stores none, so this is not a hidden preset. | The GUI shortcut. | Named recipes would touch the planner, the wire and three tests: not small. |
| C10 | Mandatory `--evaluate` on `litryn_editor_worker` and `tools/editor.mjs` | A required flag with no alternative is a single-choice selector. Trust is per document regardless. | No flag. | A real removal, but it edits the launch of about 30 test drivers: not small. |
| C14 | `litryn_editor_view`, `litryn_editor_action`, `litryn_editor_caret` and the rest of `src/editor_*` | No `cli/` or `apps/` code includes them: 10,013 lines serve only tests and benchmarks. They are not simply dead, because 12 CTests reach the authored edit planners through them, including the deletion witnesses and negative controls, so removal has to move those witnesses to the live session first. | The planners and their witnesses, without a second session model. | Moving its witnesses to the live session first is a project of its own. |

Necessary and kept after scrutiny: `composer` (authored policy, honored by editing and output, and
required by Field Notes' mixed measures); `align`, `hyphenate`, `word-spacing` (each a
routine typographic decision used by many examples); `protrusion`; `orphans`, `widows`,
`keep-with-next` and `break-before` (ordinary pagination control).

## Measured change

Base `7add7800` against this tree. Counts come from the owners named per row, by reading the file
at each commit; nothing here is a sample.

| Measure | Before | Now | How counted |
| --- | ---: | ---: | --- |
| Native commands in the fixed catalog | 9 | 23 | `X(` rows in `src/command_names.h`; growth is the required vocabulary |
| Native source constructs in total | 20 | 38 | Catalog plus graph-collected: was `page`, `template`, `story`, `frame`, `define-style`, `parent`, `graphic`, `image`, `resource`, `furniture`, `override` |
| Ways to declare continuation | 5 | 1 | `\template`, `\story(continue:)`, `\document(continue:)`, `\document(page:)`, implicit main; now `\paginate` |
| Facts with two public owners | 5 | 0 | Content (root, story); continuation (`\template`, `continue`); page geometry (`\document(page:)`, `\template`); paint order (`z`, identifier ties); final output (`cli/native_preview.c`, the session). The SDK and GUI now speak the same exact values |
| Named special-case references in the graph | 70 | 3 | Occurrences of `main_story`, `implicit`, `\bmain\b` in `src/publishing.c` and `.h`. The 3 left are English comments on `implicit` positions |
| Paint-order references | 75 | 3 | `\bz\b` in the same files; measured before the hints naming removed fields went |
| Template references in the graph | 183 | 2 | `template` in the same files; the 2 left are the removed-spelling refusal |
| Author composition choices | 22 | 15 | Before: `objective`, `line-breaking`, `align`, `hyphenate`, 2 spacing, 3 expansion, 3 tracking, `protrusion`, 8 scoring and `composer`. Now: `objective`, `align`, `hyphenate`, the min, desired and max of three ranges (desired glyph scaling fixed at 100%), `protrusion`, 2 scoring and `composer`. C2 would take this to 14 |
| Declaration fields | 90 | 81 | Hand-summed from each declaration's field table. Before: furniture 8, parent 1, page 6, template 10, story 5, paragraph 8, define-style 5, frame 13, graphic 11, image 11, resource 2, `\document` 4 plus its page record 6. Now: furniture 7, parent 1, page 5, flow 11, occurrence 3, story 4, paragraph 9, define-style 5, frame 10, graphic 8, use 3, image 8, group 1, region 1, resource 2, `\document` 3. Planner-only tables are excluded |
| Compile flags | 0 | 16 | `"--` literals and `-o`; there was no standalone publisher |
| SDK mutation kinds | 18 | 26 | `commandFields` keys; added `page-tree`, `frame-fit`, `story-style`, `story-flow`, `graphic-edit`, `image-edit` and others; removed `object-arrange`, `frame-delete` |
| DOM controls | 228 | 276 | `<button`, `<select`, `<input`, `<textarea` in `index.html`; 4 z inputs and 12 scoring controls removed, Layers and semantic controls added |

### One graphics model

The composition amendment against the page tree it extended (`e489ca9e`). Field counts are the name
tables in `src/publishing.c`.

| Measure | Before | Now | How counted |
| --- | ---: | ---: | --- |
| Paths to a visible region of an image | 2 (crop then fit, each clipping its own way) | 1 (placement, then its group's `clip`) | `crop`, the fit-dependent clip in `page_geometry.c`; now one clip step |
| Clip mechanisms | 1, private to images | 1, general: rectangle, ellipse, path, boolean or `bounds`, on any group | `effect.clip` |
| `\image` fields | 8 | 6 | Removed `crop`, `adjust` and `output`; fitting, alignment and clipping are its group's, a photo adjustment is a new image, and output is a document layer's |
| `\group` fields | 1 | 9 | Each a named operation in [AUTHORING](AUTHORING.md#visual-composition) |
| Root declarations | 11 | 13 | Added `\shape`, `\artwork` |
| Competing paint orders | 0 | 0 | Unchanged: sibling order; effects add no ordering input |
| Neutral documents whose PDF bytes changed | | 0 of 35 | Every bundled document compiled by both builds and compared |

**Workflows that now share the same operations.** A rectangular crop, a circular crop, a clipped
composition of several objects, a boolean window and a clipped text frame are all `clip:` on one
scope. A figure's artwork, a mask's input and a page's tree are all the one ordered tree. A group's
fit, a figure picture's fit and Fit once are one calculation, and a crop is its group's
`clip: bounds`.

**Which options remain, and why.** A group's `fit` and `content-align` express an ongoing decision
that cannot be derived when the box changes. `origin` is authored because a derived one would move with the
selection. Whether a layer prints is authored, `\document(non-printing:)`, because workspace Hide
must not change a publication.

**Properties that became derived.** A cropped image's visible rectangle, a boolean's rings, a
group's bounds and accumulated matrix.

**Source forms removed or consolidated.** An image's `crop:`, `fit:`, `align:` and `clip:` are
unknown fields; their meaning is its group's box, `fit`, `content-align` and `clip: bounds`.
Clipping, fitting, masking, opacity and transform have no second spelling on leaves: they belong to
`\group`; an image has no adjustment, since a photo adjusted is a new image. A figure's picture is a
`\group` around an image of a file or one artwork use, in its body.

**Implemented and verified.** Each example is in `examples/composition.litryn` unless named.

| Capability | Evidence |
| --- | --- |
| Rectangular crop as a group's `clip: bounds` and the image's placement, with the file's bytes kept; Crop editing the image's group or wrapping it | `test_composition` (`image_tool_actions`), `test_composition_output`; Crop tool stages of `editor_composition_browser` |
| Circular, path and boolean clip through one mechanism; clipped composition of several objects | `test_composition`, `test_composition_output`, `test_path_geometry` |
| A group's contain, cover and stretch of an image at its natural size; Fit once writing it as the image's placement | Stage "fit once versus continuing to fit"; 1000×500 into 300×300 and `image_tool_actions` in `test_composition` |
| Nested transforms and clips, with edit geometry | Stages "a handle under a transform" and "text is decided per frame" |
| True group opacity over overlapping shapes; alpha mask from artwork alpha | Pixel witnesses in `test_composition_output` |
| Editable boolean operands, painted and used as a clip; Convert to path as one Undo step | `test_path_geometry`; stage "convert to path" |
| An image's own samples in PDF and SVG; an adjusted photo as a new file beside the original | `test_composition_output` (`image_sample_evidence`) |
| Shared paginate artwork and a page's addition | `test_composition_output`; stage "shared and local" |
| Workspace Hide against an authored non-printing layer | Stage "Hide is this workspace only"; `non_printing_evidence` in `test_composition_output` |
| Same bytes by drag, button and SDK | Stage "the SDK writes the same bytes", on native and Wasm routes |
| Refused references, cycles, effectful ungroup, stale revision and exhausted limits change nothing | `graph_refuses` and `plan_refuses` in `test_composition`, limits in `test_path_geometry`, SDK stale stage |
| Same image files across CLI, native and Wasm | `composition_hosts` |

Gate results for these are in [STATUS](STATUS.md#verification).

**Deferred explicitly.** [ROADMAP](ROADMAP.md) F16: further compositing, including luminance masks
and blend modes. F17: stroked shapes. Current refusals: rotated or scaled
frames refuse visual text and offer Reveal source, and a translated frame whose local box overlaps
another refuses too. Layers drag does not autoscroll.

**What disappeared.** Five competing continuation owners, the reserved `main`, its conditional
creation, default page and reading priority; two public stacking systems; the `page:` and `occurrence:`
object fields, now containment; the `native_preview` path as a second final-output route;
the single-valued line-breaking selector; public percent and ppm spellings in source; paragraph
scope hidden in `\format` options.

**What remains necessary.** The vocabulary grew on purpose: headings, lists, references and figures
need names. A paginate's text needs no position leaf: it fills the page minus its margins. The paginate, frame and page trio is the one model; its fields are
what geometry needs. `litryn compile` flags exist because a publisher has inputs. Declaration
fields fell slightly while capability grew; flags, SDK kinds and controls rose with it, so the
simplification is in ownership and special cases, not in a smaller option count. Nine
candidates above are the remaining reductions, open for decision.

## Removed

Each row was retired with no alias, wrapper or migration, and the language keeps no record of it:
an old name is simply unknown. Files that use one stay byte-exact, editable and saveable.

| Old | New | Reason |
| --- | --- | --- |
| Root prose | `\paginate(s){...}`; refused with hint 3005, exit 3 | Stories own content; root prose was a second owner. |
| Bare Content group at the root | Same; hint 3006 | No construct receives it. |
| Registered or native call at the root | Inside a paginate or story; hint 3007, not run | Admission comes from grammar, never from running a callback. |
| Second root `\lua` as prose | One setup; hint 3008 | The root has one setup. |
| Reserved story `main`, conditional main story, `@main/N` guarantee | `main` is an ordinary identifier | No name may be privileged. |
| Implicit continuation of `main`, default page, empty page for empty source | Authored `\paginate(s){...}`; empty source has no pages | No hidden geometry; a page must have an owner. |
| Main-first reading priority | `reading-order`, otherwise declaration order | Order has one rule. |
| Editing the implicit continuation declares it; Linked frames refusal for it | Edit pages edits a declared `\paginate` | There is no implicit continuation. |
| `litryn_publishing_view.main_story`, `.declarations`, `story.main`, `sequence.implicit`, `litryn_publishing_root_declaration` | Removed | Nothing reads a privileged story. |
| `LITRYN_VISUAL_DIRECT_ROOT`, `LITRYN_VISUAL_ADMIT_ROOT`, `policy.direct_root`, `targets.direct_root` | `LITRYN_VISUAL_DIRECT_STORY` | Text authority is story-owned. |
| Inspection flag `direct_root` | `direct_source` | The flag names source admission, not a story name. |
| Wire: `mainStory`, `story.main`, `flow.implicit` (version 39) | Removed (version 40; header 120, story 96, flow 288 bytes) | Same. |
| GUI labels `main story`, `main (document pages)` | The story's own name | Same. |
| `\template` | `\paginate(s, ...){...}`. A paginate's omitted margins are the language default 0.75in, where a template's were zero | One owner of continuing text; "template" now means a starter file. |
| `\story(continue:)` (the `continue` field) | `\paginate(s){...}` | Same. |
| `\document(continue:)` | `\paginate(s){...}` | Same. |
| `\document(page:(...))` | `\paginate(s, width: ..., height: ...){...}` | Geometry was owned twice. |
| `authoring:1`, `layout:(...)` document options, Writing and Optimize modes, greedy breaking | Unsupported options, located; the document's composer always applies | One composition model. |
| SDK `object-arrange`, `frame-delete`, the `delete` operation of `graphic-edit` and `image-edit`; wire operations 29 and 53; `litryn_publishing_arrange`, `litryn_publishing_delete_frame` | `page-tree` with `front`, `back`, `delete`; wire version 44 | The same facts had several checked routes. |
| `\page(margin:)`, its wire word and its fact | Frame coordinates and `inset`, a `\paginate`'s margins | A run with `margin:1in` and with none produced byte-equal PDF and SVG: it moved nothing. |
| Guards for `LITRYN_COMPOSITION_PURPOSE`, `initialTemplate`, `body.template`; the always-zero `safe_retirements` counter | Removed | They refused inputs no current code can send, and counted nothing. |
| Deletion, break and paste refusals for `1.`, `=`, `>`, `+`, `/`, `` ` ``, `$` at a new line start | Those bytes are ordinary prose; only `--`, `[` and `{` still refuse | They defended list and heading markers the grammar no longer has. |
| `line-breaking` (`optimized`, `greedy`) | Located refusal naming the field | A selector with one value offers no decision. |
| `scoring.authored-hyphen-penalty`, `scoring.fitness-demerits`, `scoring.consecutive-hyphen-demerits`, `scoring.final-hyphen-demerits`, `scoring.expansion-cost`, `scoring.tracking-cost`, their SDK fields, GUI Apply forms and profile fields | Fixed in the engine: the authored hyphen penalty equals `auto-hyphen-penalty`, the others zero ([EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md#objectives-scoring-and-deterministic-selection)); located refusal naming the field; wire version 44 | No bundled source set them, and an author could not predict their effect. |
| `word-spacing:(stretch-percent:)`, `shrink-percent`, `font-expansion:(stretch-ppm:)`, `shrink-ppm` in source | Ratios: `word-spacing:(max:150%)`, `glyph-scaling:(max:101%)`; unknown field | Exact Ratio with a stated basis; encodings stay internal. |
| `word-spacing:(stretch:, shrink:)`, `font-expansion` and the composition `tracking` (`off`, `on` or a limit record) | The range records `word-spacing`, `glyph-scaling` and `letter-spacing` of `min`, `desired` and `max` (LANGUAGE_12 §6); the old names are unknown | One range shape for the three, merging by name; letter spacing on InDesign's basis, a share of the face's own space. |
| SDK and GUI fields `stretch-percent`, `shrink-percent`, `stretch-ppm`, `shrink-ppm`, bare `stretch`, `shrink` and integer limit values | Value-matrix paths such as `word-spacing.max` with exact values such as `150%`, `99.9999%`, `-0.4%` | Fixed encodings stay on the private wire. |
| `profile:latin-v1`, `protrusion:latin-v1`, `policy` | Unsupported spellings, located | Hidden preset identity. |
| `\format(paragraph:)`, `\format(composition:)` | `\block(, composition:)`; refusal names it | An option must not change structural scope. |
| `\em` | `\emph`; `\em` is an ordinary generic command | One spelling. |
| Markup shorthand, source constructors | Native vocabulary; marker bytes are prose | Grammar stays fixed. |
| Trailing `-- note` after text or in an argument list | A whole-line comment; mid-line `--` is prose | Comments stop breaking shell flags. |
| Prose `\x[[a]]` or `[[` right after a command position | A literal group opens; escape `\[[` to keep prose | One literal form. |
| `\command` named `heading`, `verb`, `verbatim`, `command` or another built-in, or `index`, `cite`, `bibliography`, `glossary` | Refused at the declaration | Reserved vocabulary is not declarable. |
| `examples/editor-starter.litryn` (`\blankline` at the root) | `examples/starters/blank.litryn` (`\paginate(text){}`) | New copies an ordinary starter. |
| Caret-only `\blankline` written for a new story, and kept as the last marker | `\story(s, through: [frame1]){}` and a transient caret line; deleting the last text empties the braces | A caret needs no source marker. |
| **Start writing** (inserted `\blankline` at the root) | Empty state offers **New…** and **Show source** | Empty source stays empty. |
| `litryn compile` of empty source: one empty page | `--check` and facts report zero pages; PDF and SVG exit 8 | A proof must not fabricate a page. |
| `z:` on `\frame`, `\image`, `\graphic` and `\override`, identifier tie-breaking | Sibling order in the page tree | Two public paint orders contradicted each other. |
| `page:` on placed objects | Containment in a `\page` body | A field could contradict the tree. |
| `\frame`, `\image`, `\graphic` as root declarations | Children of an ordered body; hint 3009 | Page ownership has one representation. |
| Paint order inputs in the frame, image, graphic and parent panels; `z` furniture override field | Layers | One owner for paint order. |
| Wire: `z` words in graphic, image, frame create and properties and furniture override payloads (version 40) | Removed (version 41; `paint` read-only on rows, owner, node and layer records added) | Same. |
| `crop:[x,y,width,height]` on `\image` and the wire's four crop words | Placement plus `clip:`; located hint; wire version 42 | Crop owned visibility and placement at once, and fit changed what its clip meant. |
| The rule that every group child uses page coordinates and groups have no effect | Children use their parent's coordinates; a neutral group is the identity | The first milestone's restriction, superseded by D0a. |
| `cli/native_preview.c` as a final-output description | `litryn compile` over `cli/publication_compile` | One publisher. |
