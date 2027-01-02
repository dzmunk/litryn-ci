# Publishing

This contract owns Litryn's one document model and how a document becomes a publication: the
root, paginates, pages, stories and frames, the ordered page tree and visual composition, tables,
block placement and pagination, exact values, the publication the editor and every output share,
images and project bytes. The language's forms and their user-facing rules are
[LANGUAGE](LANGUAGE.md) (§4 the two models, §5 visual composition, §7 pages); text inside a line
is [TEXT_COMPOSITION](TEXT_COMPOSITION.md); what is made of a publication is [OUTPUT](OUTPUT.md);
edit authority is [EDITING](EDITING.md); the editor's wire and controls are
[EDITOR_APP](EDITOR_APP.md).

- **One model.** Pages own physical geometry and order; frames own placed regions; text has one
  owner, a `\paginate`, whose text runs through as many generated pages as it needs, or a
  `\story`, whose text runs through the frames its `through:` list names. There is no
  prose/publishing switch, no source conversion and no older source format; opening a file never
  converts it or grants evaluation trust. "Template" means only a starter file copied at New.
- **Three operations.** Fixed publication: `\page` and `\frame` place named regions exactly, and
  text beyond the last frame is overset, visibly, never discarded. Intrinsic pagination:
  `\paginate` derives the pages its text needs at its place in page order, nothing of them written
  to source. Source-authoring assistance: checked planners insert, change or delete ordinary
  declarations, keep unrelated bytes, leave omitted defaults absent and write exactly what a
  person could type.
- **One composition** serves editing and every output. The paragraph and line composers are
  authored choices, never quality levels chosen by timing; there is no Writing/Optimize split,
  quality upgrade or typing-time downgrade, and typography stays on during input. Cold and
  incremental results agree across edit history, cache state and runtimes. A failed layout keeps
  acknowledged source and history; old paint shown while a render is pending has no authority.
- **Derived, never stored.** Generated pages and frames, layout and publications derive from
  source on every composition; they are never written, saved or recorded as Undo steps. The same
  bytes compose to the same layout whatever the history: typing across a page boundary and undoing
  restores the page count by recomputation.
- **Reuse is proved.** Exact dependency matches may reuse plans and records with fresh mappings and
  placement; cold/full routes and cache-off controls stay independent oracles at every step.
- **No artificial limits** ([DEVELOPMENT](DEVELOPMENT.md#no-artificial-limits)): pages, frames,
  stories, artworks, values, nodes and bodies have no count ceiling; memory bounds a document. The
  bounds that remain are listed under [Limits](#limits).

| Build flag (default OFF) | Adds | Requires |
| --- | --- | --- |
| `LITRYN_BUILD_PAGINATION` | `litryn::pagination` ([Fixed-extent pagination](#fixed-extent-pagination)) | `LITRYN_BUILD_LINE_GEOMETRY` |

The rest of the text stack's flags are [TEXT_COMPOSITION](TEXT_COMPOSITION.md#pipeline-and-build-options);
the publication stack's are [OUTPUT](OUTPUT.md).

## Document model

### The root

The root admits declarations, definitions, imports, setup, whitespace, comments and the preamble,
each on its own line: `document`, `style`, `let`, `command`, `use`, `font`, `page`, `spread`,
`paginate`, `story`, `include`, `artwork` and one `\lua{...}`. Placed objects live in
[ordered bodies](#the-page-tree). Anything else has no owner and is refused where it stands: root
text, a bare `{...}`, a call of a declared or an unknown command, native vocabulary (`\heading`,
`\blankline`), a second `\lua`, a declaration inside a line of text. The decision comes from the
grammar and the declared names alone, before evaluation: no call is run to see whether it returns
Content. The refusal names its location and says to put the text in `\paginate{...}`, or where a
built-in command belongs, in the problem list, the SDK and `litryn compile` stderr (exit 3). A refused document keeps its exact
bytes and stays open, editable and saveable; nothing wraps, assigns, migrates or hides it.

- **Empty source** (whitespace, comments, a BOM or only `\document(...)`) is a well-formed document
  with no paginate, story, page or frame, and opening it changes nothing. Output needing pages says
  so: `litryn compile` to PDF or SVG exits 8, the session's proof refuses, preflight and facts
  report zero pages, and the editor offers New and the source. An authored empty `\page` is one
  blank page.
- **A story alone places nothing.** Until a frame reads it, it is valid content reported
  *unplaced*: preflight blocks export (exit 7) and the status and inspector show it. Deleting a
  story's last frame leaves its text in place and unplaced.
- **No privileged name.** `main` and `body` are identifiers like any other; neither the first nor
  the only text has special semantics, and renaming changes nothing else.
- **Anonymous Content** stays with the construct that receives it (heading and list bodies, inline
  scopes, arguments, captions, furniture, generated Content); an unused argument's Content is
  never evaluated.
- **`\document(...)`** holds document-wide defaults and creates nothing
  ([LANGUAGE](LANGUAGE.md#root-configuration-and-values)).
- **Names** follow [LANGUAGE](LANGUAGE.md#names). Pages, frames, stories and paginates share the
  element-id namespace with headings, figures, equations and tables: a duplicate page, frame, story
  or paginate is problem 3271 at the later one's id, which is left out: the element stays, and
  references reach the first. A duplicate heading, figure, equation or table (a Lua-generated one
  included) is 3271 too. Declarations named alike are 3168; a `\let` or an
  artwork input named like a word of an option reading its kind is 3272. Forward references are
  allowed. Missing, duplicate, cyclic and malformed values are located problems, each
  standing in ([LANGUAGE](LANGUAGE.md#problems-and-their-stand-ins)).
- **Order.** Declaration order is page order (pages, spreads, paginates, includes). Reading order
  is page order ([LANGUAGE](LANGUAGE.md) §12 "Reading order"): a paginate's text at its first page,
  a story at its first frame. `reading-order` moves the listed stories to the front. An unplaced
  story remains outside reading order even when listed.

**Styles and libraries.** A starter is copied once at New; a `\use` library is a live
relationship ([LANGUAGE](LANGUAGE.md#project-local-libraries)): each file keeps its bytes and
identity, and library edits reach dependents at their next prepare, with no revision, journal entry
or Undo in the document. A library's artwork is used as the document's own are, its inputs given in
the document's names and its body read in the library's. Composition settings, `composer:`
included, resolve field by field by [LANGUAGE's resolution](LANGUAGE.md#resolution). A style's
chain is of any length; cycles and dangling bases refuse.

**Books.** `\include` stands for the file's root declarations in order
([LANGUAGE](LANGUAGE.md#books-included-files)). The model stays one graph, one page sequence and one
paint order; only Source differs, each file keeping its bytes and origins, so the main file's
session edits the main file alone.

### Paginate and page order

A paginate's options and defaults are LANGUAGE §4 and §7 (A4, 1in margins, a 4mm gutter, one
column), so `\paginate{...}` is complete. Its optional subject names both the paginate and its text.
Id-less objects have derived names no source can spell: `@frameN` (a frame holding its own text),
`@paginateN` and `@pageN` (numbered in source order among the id-less of their kind), the text
`@@paginateN`, its pages `@@paginateN/k`, an id-less frame's story `@@frameN`, an undeclared artwork
(a one-off mask, a shape in text) `@artworkN`, offered in no artwork list. Requests naming them
carry their revision, and the editor drops a selection, chosen frame or page, Layers row state or
story view held by such a name (or `#N`) when an id-less object is added, removed or reordered
before it. Edits writing options to an option-less paginate add a list, and removing the last option
removes it: no edit writes an id or `()`.

Each generated page's text area is the page minus its margins in equal columns; a text area or column
measure that is not positive refuses as geometry, located, before layout. A paginate expands at its
declaration position to its current occurrences. A page's display number is its position in the
resolved order, not an identity; generated pages and frames are `@id/N`, distinct from page numbers,
source spans and editing tokens.

- **Paper.** `size:` is exact (a millimetre is 5/127 inch); with `width:` or `height:` it is 3051.
  **Paper** writes or replaces `size:` in one step (None removes it), replacing a written `width:` and
  `height:` in the same edit, and a comment inside them refuses (3326).
- **Insets.** An edge record naming an unknown edge or one edge twice, or `inside` or `outside` beside
  `left` or `right`, is 3052. Properties writes one edge, adding the record
  or splitting a single length into four edges. Document defaults reach each producer nearest first, records merging by edge and
  decorations by key, a decorations list replacing every key; an inherited `first:` does not apply to
  a designed page, and one written there is 3050.
- **The page box.** Bleed and `slug:` are measured from the trim; the media reaches the farther of the
  two on each edge (PDF MediaBox and CropBox; BleedBox the bleed, TrimBox the paper). A frame past it
  warns (4003). `paper-color:` is painted under every page in the preview, where `paper` stands for it; output
  leaves the paper unprinted and `paper` prints no ink.
- **Columns.** Balance, rules, a frame's vertical alignment, first baseline and auto-size are LANGUAGE §5
  and §8, placed by [Paragraph flow](#paragraph-flow). A column rule's gutter middle is the box's left
  plus k column widths and k − 1/2 gutters, the width taken once; a shaped or path frame has no columns
  to rule.
- **Auto-size frames in the editor.** Properties' **Automatic size** (none, width, height or both) and
  **Grows** (down or up) are fields of the page's tree (`LITRYN_PUBLISHING_TREE_FIELD_AUTO_SIZE`,
  `_GROW`). A size taken from the text is written by no option; one no longer taken is written in whole
  steps of the frame's unit that hold the text, the edge it does not grow from staying where it is. A
  Width or Height the text gives is shown read-only, a canvas resize changes the other one alone and is
  refused where both are automatic, and Fit frame to text leaves the height unchanged.

**Pages written inside a paginate** follow the generated page holding the last line set before them,
found line by line during sizing; that page fills normally. A line stands where its own words are
written in the paginate's file, and one of a contents or of a call's where that is written; an
endnote's stand where it is collected, at the `\endnotes` or at the call that made one, and a
footnote's are not asked. They take the paginate's paper and decorations unless they give their own,
hold the full page tree and move with their paginate. In a story, frame text or artwork, `\page` is
not a command of the text. A spread written there is placed alike.

**A text owner's starting style and footnote area** are its `text-style:`, `footnote-rule:` and
`footnote-space:` ([LANGUAGE](LANGUAGE.md#frames)). A text owner takes no composition
of its own: a `\block` wrapping its text does, which the story composer control adds, changes or
removes in one Undo step.

### The paragraph box

A paragraph's box (`fill:`, `stroke:`, `corner:`, `inset:`, `box-width:`) resolves and never
inherits as [LANGUAGE](LANGUAGE.md#the-paragraph-box) says; a `corner:`, `inset:` or edge record may
be a `\let` record, read as if written in place. `\format` refuses the box options and draws no box
for a style it applies, and a document style's box applies to no paragraph. A boxed block in a
table cell stands in the cell's content as in a column, the row as deep as the box.

- The left and right insets narrow the measure, so lines break again, and the left one moves them
  in whatever their direction (a list's marker hangs moved by it). The top and bottom insets are
  inside the box; the first paragraph's `space-before` and the last one's `space-after` stay
  outside, and at a column top, where `space-before` drops, the top inset stays.
- `box-width:` `column` (default), `text` (as far as the lines reach, widened by the side insets)
  or a positive length from the column's or cell's start edge (its right edge where the box's first
  line there is right to left); it sets the box only, never line breaks.
- Adjacent paragraphs whose boxes are equal, every value equal however written, share one box; a
  list's marker stands in its item's box.
- Paint: behind the text, after the frame's own paint, in the frame's scope, fill then stroke with
  its corners. Each column, frame or page a box has lines in draws one part, from its first line's
  top to its last line's bottom there, widened by the top inset where it starts and the bottom one
  where it ends, never beyond its column. Where a box breaks it is open: that edge undrawn, its
  corners square, a rounded box stroked by one line drawn as the outline open there; a rule above
  is drawn once, where it starts. A box stroked by edge may round its corners, its edges running
  along their arcs ([Drawn shapes](#drawn-shapes)).
- Wrong values in a style are a frame's problems (3070 corner, 3071 edges, 3052 inset, 3072
  box-width), located; as a `\block`'s own option the value is refused where written. Not
  implemented: a boxed block inside another, or in a quarter-turned cell (refused where written);
  the box as a frame's object style; the editor writing a
  `\block`'s own box options.

A paragraph's plan is keyed by its narrowed measure and its left and right insets apart, so a
changed inset composes it afresh and an unchanged one reuses it; the box's paint is derived again at
every composition. Edit Style's **Paragraph box** shows the options the style writes (*Written on
this style*); Fill, Stroke, Stroke width, Rule above and below with their widths, Corner (all four
as one length), Inset (one length in points, 0 removes) and Box width (`column` removes) each write
one option of the `\style` in one Undo step; a box option is removed in Source, a value reading a
shared value is changed at its `\let`, and a library's style in its own source.

### Continuation

Each frame has one text owner (LANGUAGE §4 rule 4): its own text, or the one story whose `through:`
list names it; a frame has no story field. A frame's own text is a story of its own, `@f` for
`\frame(f, …){…}`, else `@@frameN`, which Rename refuses as derived; it takes no story options, its
frame is in no list, story style, composer, thread order, Extend and Draw next frame refuse it, and it
is deleted with its frame. A story without `through:` is 3046; a frame with no owner, with two, or
without text and without an id a list could name is 3047; a frame named twice in one list is refused;
`through: []` is unplaced. A story in frames stops at its last frame and never continues onto generated
pages; text never searches other frames or another text's pages.

**Occurrences.** Paginate P has as many occurrences as receive its placed lines, at least one: a
paginate with no text has one editable page. An empty text has one transient caret line in its first
region, not source and painting nothing (unlike `\blankline`, `\newline` or a space): typing on it
inserts between the braces, Enter makes two real empty paragraphs, and deleting the last text empties
the braces again. An unplaced empty story has no caret.

**Sizing.** For each paginate in page order the producer composes its text against the remaining
capacity, records the occurrences used, then composes the publication against the resolved graph and
checks it uses exactly those. Regions are consumed monotonically under keep, widow, orphan and break
rules; no search repeats with one more guessed frame. Sizing starts from the current occurrences
plus a quarter (at least sixteen) and, while a paginate is overset, at least doubles it (more when
it filled its capacity and its placed lines' rate implies more, an eighth spare), reusing the last
pass's plans, each pass composing the whole text on one capacity graph built for it. The first
capacity is known from the counts (a graph has at most two pages a declared page and one an
occurrence); only a graph that could near the 32-bit page numbers' end is built first to count its
pages. Growth ends, as what no column from where it stands on has room for is set there all the same
([Paragraph flow](#paragraph-flow)): every page holds a line of the text or of its notes, but one
passed over for more room or for the side a break asks for (`flows_are_sized_whole`). A line
standing over an object that covers the column of every page there is has a page of either side more
looked at, since one may leave it room (`litryn_native_publication_count_open`). A pass draws
nothing: once its lines are placed they show the occurrences used, the pages its breaks open or
leave blank and where its written pages stand (`litryn_native_publication_flow_placed`). Under a
binding, written pages are placed where the last pass found them and composition repeats, at most
once more than there are written pages, until their sides settle. Each prepare reports `ready` or
`limit` (more pages than a 32-bit page number counts), with the count of unplaced stories. A refused
evaluation stops sizing with the final report. No outcome relaxes typography, shrinks text or drops
content; source and Save stay available.

Sizing and the retries at an estimated count use the same placement rate.
When any body line is overset, pagination defers all footnote lines, including those
whose marks fit. Their areas already reduce the available space for body text.
Project only the body lines at the observed body rate in this case. Once the whole
body fits, both totals include note lines. Counts guide allocation and retries.
Only the resulting placement proves the count.

**Exact counts first.** With plan reuse, sizing tries the last ready flows: their counts, the pages
breaks opened or left blank in them and the places of their written pages. The composition is kept
only when its placed lines show the same, every line placed with no spare occurrence. Else what they
show is tried, and what that shows in turn, three times at most (a text that stopped short keeps the
occurrences it used; an overset one adds what its unplaced lines would fill at its placed rate, one
occurrence at least; `LITRYN_PUBLICATION_SPECULATION_ESTIMATED`), kept by the same proof alone, and
failing that the text is sized as above (`flow_counts_tried_first`,
`breaks_are_counted_from_the_lines`). So a break put in, moved or taken out costs what it moves,
and only a page written anew in the text, or no longer, is sized. A composition at tried flows
stops as soon as a story's placed lines show another: placement alone decides that, so its geometry,
display and capture, always discarded, are never made (`litryn_native_publication_request.held`,
`speculation_stops`); every other flow keeps its counts. When the count changes, the graph for the new occurrences takes its authored text items
from the current graph. The source, revision, source ID and authored result must still match.
Only those items are shared. Occurrences, page dependencies and layout are computed at the new
counts. Verification also builds the items independently. Output equals cold composition either
way and cache-off stays cold.

**Notes.** An endnote's body is set where `\endnotes` collects it and sizes that text. A footnote
makes a column's capacity depend on what it holds, which composition carries (the area's height and
the note lines owed). Bodies are entered after their text when their mark is met, composed once at
the thread's narrowest measure to learn their heights and again in order, and placed in footnote
areas appended as columns of their own, each at its column's foot, in units: a marker with its line,
a drop cap's lines together, a split paragraph's lanes in their least band, and the lines the note's
keeps hold together where its column has room for them. A mark's line places its note's first unit;
the rest waits (the cursor's `held`) until the first line, that one or a later one, below which the
text's own keeps let the column end, or until the text leaves the column, so that a keep group finds
the room it would have without the note's further lines (`litryn_optimizer_note_place`). Where no
column, as far as the next frame's or page's first, holds a line or a keep group with what its notes
ask, the notes give way: it stands at a column's top, and as many of their lines as fit follow its
last one (`litryn_optimizer_notes_yield`). An area
stands below its column's text, whose foot is its lowest line's end or its lowest table row's: the
cells' insets, the row's least height and the footer rows repeated below it counted, for which every
body row's notes leave room once the table has parted. A note carried past the last column is
overset and grows a paginate.

### The page tree

Paint order and containment have one representation: ordered bodies (`\page`, `\spread`, `\group`,
`\artwork`).

- **Sibling order is the only paint order.** Earlier siblings paint first; a group paints its
  descendants contiguously at its position. No identifier, page position, reading order or thread
  order orders paint, and there is no `page:`, `z:` or identifier tie-break. Renaming does not
  restack, and restacking does not rethread. Each leaf's flattened position is derived once per
  graph build and carried on its row.
- **A body holds** `\frame`, `\image`, [drawn shapes](#drawn-shapes) and `\group`, at most 15 levels
  of group with a leaf as the 16th (3011); a document holds any number of nodes and bodies.
- **A group, a picture, a drawn shape and an artwork's use may have an id**, one of the elements'
  on a page and one of its own in an artwork or a drawing set in text ([Names](LANGUAGE.md#names)).
  Without one each is node N of its revision, `#N`, in the editor and the SDK, never saved and
  renumbered when the tree changes. Two are never one: an input, an `area:` or a shared value
  reaches exactly the object that reads it.
- **Containment is the only page ownership.** No parent, page or rank field could contradict it.
- **A neutral group is the identity**: with no composition property its children keep their
  parent's coordinates, it paints nothing and its bounds are derived; an empty group paints and
  places nothing and keeps no page alive.
- **Decorations paint first**, each named artwork whole, in list order, before the page's own
  content ([LANGUAGE](LANGUAGE.md) §7). A list sets every page and a record the pages its keys name,
  each key merging over the inherited value; a record naming another key is problem 3045 (also
  `left:` or `right:` without a binding), and `[]` is none. A decoration's text repeats read-only on every
  page, a fresh copy each, read after the text is laid out, so it may hold `\page-number`,
  `\page-count` and running heads. Generated pages hold their text and decorations only: a
  `\paginate` body is its text, and no command pins an object to a generated page.
- **Paint order on a generated page**: its decorations, then its text. A frame's own paint and
  paragraph boxes come before its text; with layers, each layer paints its decorations then its
  content ([Layers](#layers)).

### Drawn shapes

`\rectangle`, `\ellipse`, `\line` and `\path` draw (LANGUAGE §5, §12 "Defaults and conflicts"), as do
a declared outline written as a command and `\union`, `\intersect` and `\subtract` with a body. `id:`,
`kind:` and `color:` are unknown options, and `fill:` and `area:` on a line.

- **Geometry.** A rectangle or ellipse takes positive `width` and `height` or `area:`; the ellipse is
  four cubics from one fixed kappa, exact under translation. `x` and `y` default to 0 on every placed
  object, and an editor move writes only the axes it changes. A line's `to:` is in its own coordinates;
  one ending where it starts is refused. A missing length or `to:` is 3014.
- **Paths.** A `via` curve is the quadratic whose control point is 2 `via` − (start + end)/2, exact and
  materialized once; `controls` are a cubic's as written. An arc (`litryn_path_arc`) is one, two, four
  or eight equal cubics of at most 45 degrees, worked out in whole numbers from its ends and its
  radius, its last end the point written. A fill closes an open outline, a stroke does not; the fill
  rule is non-zero.
  Problem 3066 locates a body holding anything but segments, drawing nothing, a `\move` not followed by
  a `\to`, a `\close` with nothing to close or followed by anything but a `\move`, and a segment outside
  a `\path`; 3436 and 3437 locate the option of a `\to` that curves it wrongly. A coordinate (or a
  control point) beyond 4096in of the origin, or more than 4,096
  segments, is 3017. Bounds (`litryn_path_bounds`) are the end points and each curve's own extremes as
  materialized: a quadratic's exactly, rounded outward to 2^-32in; a cubic's by integer halving, at
  most three units outside. Turning a shaped frame back into a rectangle writes those bounds, rounded
  up to a tenth of its unit's step ([lengths written](#source-ownership-and-editing)) where no plain
  spelling exists.
- **Paint and lines.** `fill:` and every line's paint take a colour, tint or gradient
  ([Shared values](#shared-values)); a shape other than a line painting neither paints nothing and is
  warned of (4001, [LANGUAGE](LANGUAGE.md#5-visual-composition) "Paint"). `overprint:` on a line is
  none or stroke, else 3073. Line defaults: 1pt, black, solid, butt, miter (limit 4), centred, no arrowheads; a dash repeats from phase zero, an odd list repeated as
  PDF and SVG do. A rectangle, ellipse and boolean take paint, width, dash, cap, join and position; a
  path and drawn outline every part but `offset`; a line every part but `position` and `offset`. A part
  the shape does not take, an unknown or repeated part or a wrong value is 3067 at that part; a record's
  first part decides whether it is a line or a colour. A `\let` line is used whole by its name, checked
  where declared and where used; it is no paint (`fill: hairline` is 3035) and no number.
- **Alignment** is drawn by clipping: inside, twice as wide clipped to the outline; outside, twice as
  wide clipped to its outside (a rectangle four widths beyond, outline taken out even-odd) beneath the
  fill, so `outside` on a `\path`, which may cross itself, needs a fill. Aligned strokes need closed
  outlines; both refusals are 3068. The stroke paints over the fill (beneath it when outside) as one
  more record.
- **Arrowheads** are filled in the stroke's paint, from its width w: `arrow` tip 3w beyond, back corners
  w behind and 2w aside; `triangle` base 4w, tip 4w beyond; `circle` 4w across; `bar` w by 4w across.
  Each covers the stroke's end, is never dashed, and points from the last differing point (a curve's
  control point), materialized once in integer arithmetic. A path's `start` and `end` are its first
  outline's start and last outline's end; on a closed end either is 3069.
- **Corners** (a rectangle, frame or box): one length or a record merging with zero, a `\let` record read
  as if in place (a library's on a drawn rectangle and a frame only). A negative radius, a plain number,
  or an unknown, repeated or unnamed corner is 3070; `corner:` elsewhere is an unknown option. Each
  radius is materialized once and limited to half the shorter side, Litryn's rule. The outline runs
  clockwise from the top edge's start, each corner one cubic with handles at radius × 4(√2 − 1)/3
  (Q0.62, rounded once); with no radius it is the plain rectangle byte for byte. Bounds stay the box.
- **Edges.** A box's `stroke:` may be an edge record of `top`, `right`, `bottom`, `left`, each a box line
  merging with the default; an edge unwritten, `none` or without paint is not stroked. A malformed edge
  record or a line record holding an edge is 3071, located where the record leaves its first part's
  kind; an edge record on an ellipse, line, path, boolean or drawn outline is refused as a colour
  (3059); in a geometry value `stroke:` is 3016. Edges are drawn clockwise from the top in runs of
  neighbours painting alike, each run one open outline whose ends take its cap, runs in the order of
  their first edges; four alike paint exactly as one `stroke:`. An aligned edge's line moves half its
  width (rounded once); a run's corner is where its lines cross. At a rounded corner each line follows
  the arc at the corner's radius less its shift, a run turning the whole arc and an unlike edge stopping
  at its middle with its own cap; where the shift reaches the radius the lines meet the diagonal. Arcs
  split at their middle by halving, so two edges of one line make exactly the rounded rectangle's stroke.

**Editing** writes one part or option per control and one Undo step. The tools draw
`\rectangle(x:, y:, width:, height:, fill:)` and `\line(x:, y:, to:, stroke:)`. A stroke control writes
one part into `stroke:`: replaced where written, added to a record, a bare paint becoming the record's
paint, a line with none gaining `stroke: (width: 0.5pt)`; a default removes the part, a record left with
its paint alone becomes that paint, an empty one goes. Controls are off for a shape stroking nothing, a
part it does not take, or a stroke written as a line's name (edited at its `\let`); an alignment or
arrowhead its outline cannot draw refuses. Swatches write a colour's name. A path or drawn outline is
moved by `x` and `y` only (resizing refuses), its segments and operands edited in Source; Duplicate
copies a shape's whole declaration a quarter inch on (an arranged shape refuses). There is no pen tool.

### A frame's own paint

A frame's `fill:`, `stroke:` (a box line without arrowheads, or an edge record) and `corner:` are
read as a rectangle's (LANGUAGE §5) and painted in the frame's box (`x`, `y`, `width`, `height` or
its `area:`) in its own coordinates and scope, so a turned frame turns its paint: fill, then stroke
(beneath the fill when aligned outside), before its text, at the frame's place in sibling order.
Nothing of the paint reaches the text: no property, clip or line break (a rounded corner does not
shape text; that is `shape:`). A frame in an artwork paints where it stands among the artwork's
leaves, in the box each use resolves, its text over all the leaves; a `\body` frame of a use without
a body still paints. Generated body frames of a paginate have none. With no fill and no painted
stroke a frame paints nothing.

The frame inspector's **Fill** and **Stroke** choose Clear, none, a built-in colour or one of the
document's colours or gradients; **Stroke width** merges into the stroke and is off while it is a
line's name; **Corner** writes one radius. Each is one checked edit and one Undo step: added after
the id, replaced where written, a record without a paint gaining it. `None`, `0` and every other
value are written as typed, standing over what a style gives; **Clear**, or an emptied width or
corner field, takes the frame's own part away (a record's part, the record with its last part),
and is refused with a reason where the frame does not write that part. An equal value changes
nothing, and a comment in what changes, a line's name or a corner reading a shared value refuses.
Paint written otherwise (a record, a tint) is shown as written and edited in Source. **Corners**
chooses All or one corner: one corner's change turns a one-length corner into the four-corner
record (the others copied as written), replaces, or adds after the last part; cleared, it takes
that corner away (one length becoming the record of the other three); a corner reading a shared
value or named with `\let` refuses. **Edge**, **Edge stroke** and **Edge width** change one edge:
on an edge record that edge's line changes as a whole stroke's does, `None` writing `none`; on a
stroke of one line the line is written out as its four edges with the change spliced into one
(`stroke: rust` with the bottom made black becomes `(top: rust, right: rust, bottom: black, left:
rust)`); on a box stroking nothing a paint writes `stroke: (top: rust)` and a width `stroke: (top:
(width: 2pt))`. An edge or stroke written as a line's name, a width reading a shared value, or a
comment anywhere in the stroke refuses. A part taken from the object's `style:` is
[no value of its own](LANGUAGE.md#named-styles): the box record carries each part's origin (its
fill, its stroke's paint and width, each edge's paint and width, each corner), the inspector shows
those parts in grey italics (*From its style: …*), and a change writes only that part on the
object, which merges by name with the style's (LANGUAGE "Records and lines"). **Hide** in Layers takes a frame's paint with its text, and Extend
copies it to the frames it adds.

### Spreads, sides and numbering

- **Spreads** (LANGUAGE §7): fewer than two pages or an arrangement other than `row`, `column` or
  `free` is problem 3055; only a `free` spread's pages take `x` and `y`. Its other children are in
  spread coordinates and paint after each page's own content, shifted by where the page stands, listed
  read-only on each page (`[@spread1/notes]` with layers). Shared page edges have no bleed, so
  `area: bleed` and the BleedBox stop at the spine; the slug is unchanged. A spread in a paginate's text
  takes its paper and margins and follows the page its position falls on. With a binding a root spread
  starts on a left page, a blank page `@blankN` inserted where needed; in text it waits for a generated
  page ending on a right page, one blank page inserted only when the text ends on the wrong side. Pages
  marks a spread's first page *spread* and the others *beside*.
- **Sides.** With a binding every page has a side from its place in page order. `area: margins`,
  `header`, `footer` and `bleed` follow the side; a group, one transform for every page it reaches,
  may not take a box that depends on the side (3053). Side breaks need a binding (3175); the blank
  page one inserts belongs to the paginate, counts in numbering, paints nothing (no decorations or
  column rule), is never source and warns of nothing. A page that a `break-before:` of `page`,
  `left` or `right` opens takes the paginate's `first:` decorations; one a `\break` alone opens
  takes `left`, `right` or `rest`, since the itemizer marks a paragraph whose break is a `\break`'s
  (`litryn_text_paragraph.written_break`). Composition marks the occurrences a `break-before` opens
  and the blank ones (`litryn_publishing_occurrences.marks`) as its lines are placed, through the
  flow report, speculation and the live session.
- **Numbering** (LANGUAGE §7): every page counts in page order, printed or not; letters and symbols
  repeat past their alphabet as a PDF page label does (27 is `aa`), and every PDF carries `/PageLabels`
  when any page is not numbered 1, 2, 3, …; misuse is 3056. Pages → Page numbering writes `numbering:`
  or `start:` in one Undo step; removal is a Source edit. Page numbers in flowing text settle like page
  references ([LANGUAGE](LANGUAGE.md#numbering-logical-order-and-the-outline)); in repeated text they are
  the current page's, recomputed on reordering without rewriting source, as `doc.page_number()` is.
- **Identity** (LANGUAGE §7) goes into every PDF's Info (`/Title`, `/Author`, `/Subject`, `/Keywords`
  joined with `, `), with `/DisplayDocTitle` when it has a title; Properties writes each field in one
  Undo step, keywords typed `river, survey` written as a list.
- **Print colour.** Text in the built-in `black` overprints its fill; a K100 record, sRGB black and a
  tint of black do not; text's `overprint:` (Edit Style's **Overprint**) overprints any colour or
  knocks out even built-in black. A shape's **CMYK** field writes the four shares as its whole fill and
  **Overprint** its `overprint:`. `\document(cmyk-profile:)` names a project file (3074, 3076), chosen
  in **Properties › Paper and output › CMYK profile**; with it transparency blends in CMYK in the PDF,
  without it in RGB ([OUTPUT](OUTPUT.md#print-colour)). Not implemented: spot inks in Lua, removing
  the profile in the editor, a `sha256:` pin on it.

**`area:`** (LANGUAGE §5) places a frame, rectangle, ellipse or top-level group by its page's trim
(`page`), the trim plus bleed (`bleed`) or the trim less margins (`margins`); with `x`, `y`, `width` or
`height` too it is 3053. In a decoration each page gives the box, by its own paper. It is an unknown
option on a line or an image, and an artwork use or drawn outline takes none. A group's `area:` box must
be one for every page an artwork decorates; a nested group, or `area: bleed` with side-dependent bleed,
is 3053. Layers and the canvas do not move or resize such a leaf.

### Layers

`\document(layers:, default-layer:)` (LANGUAGE §7) declares any number of layers, each name once: a
nested `layer:`, an undeclared or repeated name, layers without a default, or children out of the
declared order is problem 3054. A name is found among the layers sorted by name, and a page visits
only the layers its content paints on, so many layers cost what their content does. Each page paints
layer by layer, in each its decorations then its own content or its paginate's text (default layer
unless `\paginate(layer:)` says otherwise); a decoration paints each top-level child of its artwork
in that child's layer, one row per layer reached (`[mix/notes]`); a use (`\name(layer: …)`) paints
whole in its layer. Document layers in Layers lists each layer's top-level objects and pages; its
Hide and Lock act on every page as workspace state.

**Non-printing layers.** `non-printing:` names declared layers, once each (else 3054, also without
`layers:`); there is no other output switch. It applies to a page's top-level child on such a layer, a decoration painting there and a paginate whose `layer:` is
one. That content lays out and wraps unchanged and is shown and edited (rows marked "non-printing"), but
PDF, standalone SVG and facts paint none of it (facts keep its pages and frames, its stories empty),
tagged PDF tags none of it, a `\ref` or `\link` to it is 2003 (blocking export), and its stories are not
read or numbered. A story's frames are all printing or all non-printing, else 3065 at the first that
differs, read as its first frame's. Each layer's **Non-printing** checkbox is one checked edit of
`non-printing:`, the last cleared removing it; Hide and Isolate never change output.

**The Layers panel** shows the selected page's tree, front at the top; the SDK's `page-tree` command has
the same actions, each one checked transaction and one Undo step that keeps unrelated bytes and refuses
a stale revision with a stated reason.

| Action | What it writes |
| --- | --- |
| Reveal | Nothing; a derived row reveals its owner |
| Forward, Backward, To front, To back | Moves the declaration within its siblings, never out of its group |
| Group | Wraps a contiguous run of siblings in `\group{…}`, their lines two spaces deeper in it, geometry and paint order kept |
| Ungroup | Children replace the group at its indentation: a neutral one unchanged, a translation distributed exactly; any other effect refuses |
| Reparent | To the end of a group or the body within one body: bytes kept between neutral groups, coordinates moved by an exact translation, else a group gains a `matrix:` and a leaf refuses |
| Rename | A frame's id with the `through:` entry naming it; a group, image or shape has none and refuses as derived |
| Move | One exact delta in the parent's coordinates to each selected object's `x` and `y` (a group's own when it has an effect); one invalid member refuses all |
| Text wrap | `wrap:`, `wrap-side:` or `wrap-gap:` on the object's own call or the decoration's entry, by the writer an object in text has (`src/object_options.h`): an option equal to its default goes, `none` takes the side and the gap with it, and a wrap no text stands beside takes the side; where the object style gives one, the default is written over it. A gap given at one edge is written by edge, and four alike as one length |
| Object style | A frame, graphic, image, group or artwork use takes a named style. Only its own name is replaced, and clearing removes its binding and separator. A new binding follows the subject. The editor checks the proposal resolves before committing. |
| Delete | The selected subtrees and their `through:` entries; story text stays, unplaced if no frame remains |

Also refused: a group with its member, a noncontiguous Group, moving into one's own subtree, a target on
another page, occurrence or body, and derived rows (a paginate's text, decorations and their text).
Duplicate copies one shape or image without an id, or a frame with a fresh one. A picture keeps
its file, pin, PDF page and box, wrap, description and other options. Only its position changes.
A fit or crop window holding just that picture stays with the original. Its copy follows the
window, using the picture's own coordinates. This is refused if the window sits in an arrangement
or carries a document layer that the new sibling would lose. Groups are not duplicated.
Id-less rows are listed by kind (`Group`, `Image river.png`, `Rectangle`, …) as `#N`, their workspace
state dropped when nodes are added, removed or restacked. A comment beside a node is the parent's
trivia and stays; one inside a moved or deleted declaration goes with it; Ungroup refuses a comment in
the group's options; a comment in a value to be rewritten refuses. Decoration rows and their canvas
copies are read-only, without handles.

**Workspace state.** Hide, Isolate and Lock are keyed to identity, change no source, output, capacity or
composition, take no Undo step and are never saved; a hidden object takes no handle or click and
retires a selection or caret it held; a lock is protection from accident, not access control. A hidden
frame's text is found through each page's native line ownership and its own paint through the paints
the page section lists by frame.

### Source ownership and editing

Source bytes and one reversible journal are authoritative. Text on a generated page edits its
paginate's text through its native provenance; generated geometry is not editable as a frame, and
editing the paginate changes every occurrence by a checked source edit. Checked planners change only
the owning values: a paginate field replaces its value or is inserted after the subject (a newly set
field goes at the start of the options); an unchanged value is no edit. Page reordering moves a page
or paginate declaration with its body as a unit. A new object becomes the last child of its page's
body; a generated page takes none, so the planner refuses. Moving an object to another page moves its
declaration with any changed values; a new page follows the last declaration with the reference
page's paper (a generated page's is its paginate's). Comments, BOM and unrelated bytes survive.

**Lengths written.** A command writes only the lengths it changes, and those as a person would
(`src/source_length.h`). A length typed for it is written in the unit typed when it is a decimal of at
most six places in it. Any other is in the unit its call uses: that of the length it replaces, else of
the first length in the call's options that has a unit of its own, else points. A new drawing takes
the unit of the page's rulers, millimetres (`litryn_form_new_unit`), on a designed page and free in
text alike. Both edges settle on the nearest steps. A group made round an object (a crop, a fit,
a turn), a page added beside another and a frame added by extending a thread take the unit of what
they are made from.

What a drag, a resize or an arrow key gives is a whole number of that unit's steps: 1pt, 0.1pc,
0.5mm, 0.05cm or 0.01in. A drag goes to the nearest, and one of less than half a step writes nothing.
An arrow key moves by its distance in whole steps, one at least, from where the value stands, so the
key back returns to the same source; a value that is no short decimal of its unit (`1in / 7`) goes to
the nearest step. Objects moved together go by one distance in each unit, which keeps those written in
it as far apart as they were. A resize keeps the edge it does not move, or the centre, where it is. A
length worked out from others (a snap, Align, a copied box, a fit) is exact: in the call's unit when
it is a decimal of at most four places there, else in points to four, in millimetres to three or in
inches to nine places, and only a ratio none of these writes as a quotient. No value is rounded for
presentation.

**Group editing.** A move's delta is in the moved object's parent's coordinates for the Layers Move,
a canvas drag and the SDK alike, so a drag under a rotated or scaled ancestor maps the pointer
through that parent; resizing stays in the object's own coordinates. Moving stops at the first
group with an effect or placed object, so nothing moves twice; derived text and anchored figures move
with their frame. Reparenting keeps world geometry wherever a translation or `matrix:` can state it
(within 2^-20 inch per coefficient), not appearance in general: the object joins the new parent's
clip, mask, opacity and paint position. Opacity is never distributed; a clip or mask left is not
rebuilt on the object. Reparenting into or under a fitted group refuses (`coordinates`); leaving one,
a group takes a `matrix:` holding the fit and a leaf refuses, and the children that stay are fitted
again. Deleting or moving out the last leaf a fitted group fits refuses (`effect`); a remaining leaf
without area is refused by the document at the group (3063). Properties shows a group's Width, Height,
Fit and Content align and offers `bounds` among its clips once it has a box; removing the box removes
`fit`, `content-align` and `clip: bounds`, and removing the fit its `content-align`.

### Relationships

A field whose expression reads a [shared value](#shared-values) is an authored relationship, and no
planner overwrites it: a canvas drag, a resize, Layers Move, a reparent, the inspector and the SDK
all refuse with the reason `relationship` (a canvas gesture asks before sending anything). Fields
not changed are not touched. Two separate ways on:

- **Change for All Readers** replaces the value's expression in its `\let`; every reader
  follows. Refused, nothing written, if the document would not resolve; a library's value is edited
  in the library.
- **Use Fixed Value** replaces that field's expression with its exact current value, a length in its
  call's unit ([lengths written](#source-ownership-and-editing)); Undo restores the relationship.
  **Use fixed values and apply** does both after a gesture, one Undo step each. In Properties for
  text and Edit Style a field written as an expression shows its value and offers **Replace with
  Fixed Value**; a field typed as a value's name or an expression reading one binds it, one of a kind
  the field does not take being refused.

The inspector's **Shared values** section reads the graph: each value's exact result, how many
places read it, and which fields of a selected object read which value. Moving a declaration without
changing its values (restacking, reordering pages, reparenting between neutral groups) keeps its
relationships as written.

### Source-authoring assistance

A control writes ordinary source through a checked native planner; saved source compiles identically
with `litryn compile`, and no editor state supplies meaning ([EDITOR_APP](EDITOR_APP.md#gui-controls)).

- **Starters.** *File → New* copies a file from `examples/starters/` (`blank`, `report`, `fixed-page`,
  `editorial`) and the files its images name into a new document with empty history, through Open; no
  relation or registry remains. The caret goes to the first editable position of the first placed text.
- **Copies** write once, one Undo step, leaving no relation. *Master page* copies a designed page's
  top-level content after the target's own of each layer, ids made unique by `-N`, a frame a story shows
  joining its `through:`, and the master's `decorations:` when it has one. *Detach a copy* copies the
  artwork of a page's last decoration into the page before its own content of each layer and rewrites
  the list; it refuses a decoration painted over, a record by page, an artwork with inputs, a use entry
  with inputs or a body, an artwork frame of a story, a `\body`, and a declared command's call (Lua may
  read the page number). *Mask* writes `mask:` on a group, on the group holding a leaf alone, or on a new
  `\group(mask:)` around the leaf; a leaf writing its own `layer:` refuses.
- **Decorations and pages of their own.** Every page changes through its decoration's artwork; which
  artworks through `decorations:`; one page through a `\page` in the text. There is no per-page
  override. **Insert running head** (`\ref(\heading(level: k), which:, show:)`) and **Insert page count**
  (`\page-count`) write at the end of an artwork frame's text, one edit each (operation 90); a frame whose
  text is `\body` or unbraced refuses.
- **Fit frame to text** and **Extend to fit** act once on the selected frame's thread, composing
  proposed source in memory through the compile route with the session's fonts, resources and trust,
  and commit plain source in one Undo step; nothing reruns them and no constraint remains. *Fit* sets
  only the last frame's `height` (an auto-size frame already fits) to the least, in its unit's steps
  ([lengths written](#source-ownership-and-editing)) by binary search between its inset and its page's
  foot, at which nothing is overset; the height written was composed. *Extend* adds the fewest `\page` and `\frame` declarations, each page after the last
  frame's with its paper and bleed where they are not the document's, each frame copying its box
  (`x:` and `y:` only where not zero) and the `inset:`, `gutter:`, `columns:`, `column-balance:`,
  `fill:`, `stroke:`, `corner:`, `overprint:`, `column-rule:` and `style:` it writes itself (what its
  style gives, the copied style gives), its id the first free `frameN`, at most 16 pages
  (`LITRYN_PUBLISHING_EXTEND_PAGES`) or nothing. Both refuse with a reason and no change when the last
  frame would receive no text, the text does not fit its page's tallest height, the last frame is on a
  generated page (Extend), a proposal does not compose, trust is needed, 24 compositions were reached
  (`LITRYN_FRAME_FIT_PROBES`), or a copied value holds a comment; a plan is bound to the source,
  resources and trust it measured.
- **Workspace.** Pages marks generated pages with paginate and occurrence (`guide · 2`, `@guide/2`),
  changed for every occurrence through **Properties › Text flow**. **Write**, **Design** and
  **Review** are browser-local workspaces over one document, no mode or composition input; each shows
  overset and unplaced stories and whether an edit changes a shared style or paginate or one object.

## Visual composition

One ordered visual model serves fixed pages, generated pages, masks and figure artwork. Leaves place
and paint; arrangement, fitting, transforms, clipping, masks, opacity, blend and effects are
`\group`'s, so an object with an effect is the single child of a group with it (LANGUAGE §5, the one
order). Nesting alone never selects an operation.

| Operation | Spelling | Responsibility |
| --- | --- | --- |
| Group | `\group{...}` | Own an ordered run of visual children |
| Arrange | `arrange:`, `columns:`, `rows:`, `gap:`, `content-align:` | Place children in a row, column or grid |
| Fit | `width:`, `height:`, `fit:`, `content-align:` | Scale the children's bounds into the group's box |
| Transform | `x:`, `y:`, `rotation:`, `scale:`, `skew:`, `origin:` or `matrix:` | Map local coordinates into the parent's |
| Clip | `clip:` | Restrict painting by geometry; paints nothing |
| Boolean geometry | `\union`, `\intersect`, `\subtract` | Combine outlines, drawn or as a value |
| Mask | `mask:` an artwork or inline `\group{...}` | Multiply by the painted alpha |
| Opacity, blend, effects | `opacity:`, `blend:`, `shadow:`, `glow:`, `feather:` | Composite the finished group |

A group's object style sets its `opacity`, `blend` and effects ([LANGUAGE](LANGUAGE.md#named-styles));
its transforms, clip, mask and fit are its own options. Only these operations exist: no luminance
masks, no blend modes beyond the sixteen, no photo adjustments (a changed photo is a new image beside
the original, LANGUAGE §10). Every drawn shape and boolean takes a stroke, and a group's negative
`scale` reflects its children. A group written in text takes every operation it takes on a page.

### Coordinates

- **Page coordinates** have their origin at the trim's top-left, inches down and right. Every child
  uses its parent's coordinates; a page body and a neutral group use page coordinates.
- **Transform.** For a group, `parent = T(x, y) · T(origin) · R(rotation) · K(skew) · S(scale) ·
  T(−origin) · local`. `rotation`, `scale`, `skew` and `origin` take what
  [LANGUAGE](LANGUAGE.md#group) admits: `rotation` counter-clockwise, a negative `scale` reflecting
  through the origin, `origin` authored (never following a selection or bounds; a gesture writes the
  origin it used).
  For a single page frame, shape or image, Properties creates a group or uses its single-child
  parent. The first rotation or scale writes a fixed origin at the center of the group's explicit
  box, otherwise the center of the child's local bounds. A line uses both ends, a path its outline,
  an image its placed size. A frame sized by its text, set along a path or placed in an area needs
  an explicit reference box or pivot for this operation. A written origin always stands. Existing
  rotation, scale or skew without one keeps the zero origin. Opacity alone needs no pivot.
  `K = (1 −tan(skew); 0 1)` on the y-down page, a positive skew leaning verticals right, or `(x:, y:)` with
  `K = (1 −tan(x); −tan(y) 1)`; each tangent taken once from the exact sine and cosine in Q31.32. No
  skew is exactly `R · S`. Properties shows **Skew X** and **Skew Y** in degrees. An edit preserves the other
  axis, writing both angles when Y is nonzero and X alone otherwise. Clearing both removes `skew:`.
- **Matrix.** `matrix: [a, b, c, d, e, f]` states the whole map, `parent = (a c e; b d f; 0 0 1) ·
  local`, `a` to `d` Scalars of magnitude up to 10000, `e`, `f` absolute lengths; it stands alone,
  and one without an inverse refuses. Reparenting writes one where the parents differ by more than a
  translation.
- **Arrange** comes first: `row`, `column` or `grid` places each direct child that occupies anything
  in the next cell of a grid from (0, 0), `columns: n` wide or `rows: n` high (n from 1 to 65535),
  a column as wide as its widest child and a row as tall as its tallest, `gap:` between; a child
  stands in its cell by `content-align` (centre by default). It is moved by `T(cell start + (cell −
  extent) · share − bounds start)` outside its own map, exactly and materialized once, so its own
  `x` and `y` only say where its bounds start and may be omitted. An arranged child does not move
  alone: a drag, a Layers move or an edit of its `x` or `y` refuses. A wrong `arrange`, a count on a
  row or column, both counts, a grid with neither, a count that is no whole number from 1, or `gap`
  without `arrange` is problem 3185, located; a child without exact bounds is 3063. A group with a
  box and `fit` fits the arrangement.
- **Box and fit.** `width` and `height`, both or neither (3062), give the box (0, 0)–(width, height),
  placed by `x` and `y`; a box alone changes nothing. `fit:` maps the children's bounds (the union of
  each child's axis-aligned box: a frame's, rectangle's, ellipse's or image's rectangle, a line's
  ends, a path's or outline's points, a nested group's through its own fit and transform; never ink
  or a clip) by `T(share of the free space − scale · bounds start) · S(scale)`: `contain` the smaller
  ratio on both axes, `cover` the larger, `stretch` each its own; `content-align` (nine positions)
  gives the share 0, ½ or 1. Fitting never clips and never recomposes text: a frame under fit
  composes in its own rectangle and paints scaled. The scale may be anything Q31.32 holds. `fit`
  without a box, `content-align` without `fit` or `arrange`, and `clip: bounds` without a box are
  3062; an empty fitted group, bounds with no area, a decoration or an `area:` leaf under a fit are
  3063. The fit is exact rational arithmetic materialized once.
- **Clip geometry and mask artwork** use the group's coordinates after fitting and before its
  transform, so `clip: bounds` is exactly the box and turns with the group.
- **Values.** Any coordinate or size may read a [shared value](#shared-values), resolved exactly
  before layout. Geometry has no containing measure, so Ratio and em refuse there with the missing
  context named. Every object, a frame too, may start at negative `x` and `y`, off the page, into
  its bleed or behind a clip; a frame's columns and lines are laid out where it stands.
- **Numbers.** Lengths stay exact until the native boundary. Each group's matrix is materialized
  once, ties-even, to Q31.32; sine and cosine come from a fixed integer series, so every host
  computes the same bits. Output carries each group's own matrix, so no accumulated rounding reaches
  paint; accumulated matrices (hit testing, handles, bounds) compose by the same integer arithmetic.

### Processing order

For one group, from the inside out:

1. Paint the children in order in local coordinates, arranged and fitted.
2. Coverage is child alpha times `clip` coverage times `mask` alpha.
3. Map that layer through the transform; `shadow` and `glow`, from its coverage, go beneath it and
   `feather` masks it.
4. Composite into the parent at `opacity` (one factor over the finished children, so overlapping
   children do not show through each other) with `blend`, source-over by default.

Nesting groups gives any other order. Colours are sRGB-encoded with straight alpha, blended in the
output's device RGB without gamma correction, CMYK and spot paint included.

**Blend** names one of the sixteen modes PDF and CSS share ([LANGUAGE](LANGUAGE.md#group)); anything
else is 3095. A blended group composites into what lies beneath it up to the nearest isolated group (a mask, opacity below 100%, a blend or a clip) or the
page: SVG writes `mix-blend-mode` and isolates a clipped group; PDF makes the group, and the nearest
clipped group above it, transparency groups with `/BM`, and gives a blending page a DeviceRGB page group
over white.

**Shadow, glow and feather** are computed once in core in integer arithmetic, so preview, SVG and PDF
hold the same pixels.

- A blurred shade in RGB, grey or a built-in colour is an image of that colour; one in another ink is
  that ink through an alpha mask of the same pixels. A blurred shade may take a gradient spanning its
  pixel box; a hard one a colour only (3129). A blur is zero or at least 2^-32 inch and `feather:`
  positive, else 3130.
- Coverage is sampled 4 × 4 per pixel, blurred by three box passes per axis approximating a Gaussian of
  standard deviation `blur / 2`, and painted at that alpha times `opacity`; a pixel is `blur / 4` on a
  1/1200 inch grid from 1/300 to 1/36 inch. SVG takes a PNG; PDF a pixel of the paint under a grey soft
  mask holding the PNG's alpha byte for byte. Feather draws the group through a mask of its blurred
  coverage with each alpha `a` made `max(0, 2a − 1)`.
- An effect covers exactly what the group paints: shapes, strokes (by pen, joins with miter limit 4,
  caps and dashes, offsets exact to 1/65536 inch), arrowheads, edges, images (opaque by their window,
  transparent by their alpha), a placed SVG's paths and text, frames' glyph outlines and text rules
  through the maps that set them (each provider coordinate the nearest multiple of 2^-32), objects set
  in that text, artwork uses, masks and nested effects. A placed PDF page inside is 3131.
- Paint bounds it: the graph's bounds widened to every point painted, five widths about a stroke, and a
  1200th of an inch. Its only limit is the raster's arithmetic, 3133: over 65536 pixels a side, a blur
  past 256 inches, geometry past 2^23 samples, or a stroke dashed into over 2^20 pieces. Pixels take
  memory alone, one byte each while computed, then an indexed deflated PNG.
- A group in a page body under groups that at most move it has one raster in its parent's coordinates;
  any other is drawn once per place in page space through the map to the page, offsets, blurs and
  pixels page-space whatever its parents, the cache keyed by every map. A group in a mask's body is
  drawn in the masked scope's coordinates. A place without a map to the page, or text in a mask's body,
  is 3132; a group written in text is drawn at each place its line sets it, as its artwork twin is.
- `blur: 0` is a hard effect, vector and exact: the content copied in the paint, moved by the offset, at
  its opacity (transparent images through masks of themselves, blends dropped, text as glyph outlines,
  never text again); it makes no pixels.
- Offsets are in page space. The object does not knock out its shadow; bounds, hit regions and wrap
  ignore effects. A session keeps each effect's pixels by an exact key of everything making them;
  without plan reuse they are computed again, and `verify` recomputes kept ones.

**Writers.** In SVG a group with an effect is a `<g>` with `transform`, `clip-path`, `mask` or `opacity`,
a fit in a second `<g>`, a shadow or glow in an outer `<g>` with the effects' images; an inked effect is
a `<mask>` over one rectangle of the ink (in PDF a transparency group with no colour space). In PDF a
transform and clip are graphics state (`q cm W n`); only a mask or opacity below 100% makes a
transparency group (a Form XObject, `/Group << /S /Transparency /I true >>`, its `/BBox` the media box
and an inch about it). Nothing else is rasterized. A page holds as many masks as it paints; PDF forms
nest at most 64 deep, refused at PDF export only.

### Geometry values and clipping

A geometry call written where a value is expected is an outline (LANGUAGE §5): `\rectangle` and
`\ellipse` with positive `width` and `height` (a rectangle with `corner:`), `\path`, and the three
booleans. It paints and places nothing, and an unused one is valid. Its options are geometry only:
`x`, `y` offset it exactly; `fill:`, `stroke:`, `layer:` and `area:` there are problem 3016. `\let`
names one, and the name written as a command draws it. An outline's name is no built-in command's
(3048) and shares the declarations' namespace; read where a number belongs it is 3035. A library's
outline is used by its qualified name wherever a document's is (`\house.lens(…)`, `clip: house.lens`,
`shape:`, `along:`); renaming or converting it is the library's (the editor refuses: "edit its
source").

- **Clip.** `clip:` takes `bounds`, a geometry call or a declared outline's name, in the group's
  coordinates after fitting; a record is 3015, an unknown name refused at it. `clip: outline` is the
  children's combined area as drawn (shapes', paths' and booleans' outlines, frames', images' and
  rectangles' boxes, never a stroke) through their maps, arrangement and fit: one child exactly, more
  their union on the boolean grid. A line adds nothing. A group with no child of any area, a use of
  an artwork or text inside, a group inside with its own clip, or an outline past the shape limits
  is 3186.
- **Booleans** combine at least two operands, each a geometry call or a declared outline written as a
  command (`\ring(x: 2in)`, offset by its `x`, `y`); `\subtract` is the first minus the others. Fewer
  than two, anything else in the body, or a declared outline written as a call in a clip is 3015.
  Operands keep their source; the result is derived on every build. An empty result paints nothing and
  clips everything. Every outline fills non-zero.
- **Numerics.** Operands flatten with chords within 1/4096in and snap to a 1/65536in grid within
  ±4096in; intersections and winding are integer arithmetic, so every host derives the same rings.
  Per outline at most 4,096 segments per result, depth 8 and 16 operands (3017, also for a point
  offset past ±4096in); an outline built from itself or from an unknown name is left out and told
  there. **Convert to path** in Layers writes a declared boolean's rings as a `\path` of straight
  segments (an empty result refuses).

Clipping restricts paint and nothing else: a frame in a clipped group keeps its line breaks, story,
thread and reading order. Text inside a shape is a shaped frame's (`shape:`), along a curve a path
frame's (`along:`).

### Masks

`\artwork(a){...}` is a root declaration of an ordered composition that paints nothing by itself;
`mask: a` on a group uses its alpha, painted in the group's local coordinates (a PNG's alpha gives
gradations, its colours do not matter). Only alpha masks exist. A masked figure keeps its caption, id
and alternative text. An artwork reaching itself refuses as a cycle.

### Bounds

Each purpose has one derived bound; none is authored.

- **Layout.** Frames, figures and wraps take part: a frame's region is its authored box in local
  coordinates whatever transforms or clips it; a figure's is its declared `width` and `height`; a
  wrap is its object's box or outline ([Objects in text](#objects-in-text)).
- **Painting.** The transformed, clipped extent of a node, used only for inspection.
- **Selection and handles.** A leaf's authored box through its accumulated matrix; a group's the union
  of its leaves' in its parent's coordinates, never an origin.
- **Hit testing.** A leaf's visible box under its matrix. Native text geometry is frame-local: the
  pointer maps through the frame's inverse matrix into a query narrowed to that frame (other frames'
  coinciding local boxes neither answer nor make it ambiguous), and caret and selection draw under
  its matrix, so any invertible frame takes text where it paints.

`scale` paints the same lines larger; changing a frame's `width` recomposes it. No group action
rewrites a font size or reflows a frame.

### Reusable compositions

An `\artwork` paints nothing by itself; its name written as a command places it (LANGUAGE §12 "Names in
use", "Inputs"), and `decorations:` paints it on every page. Uses stay live.

- **Size** is [LANGUAGE \image](LANGUAGE.md#image)'s "Placed pictures size alike". Turning,
  clipping, masking or fading needs a `\group`. An artwork named like a built-in command, or an
  unknown name in a page body, is refused at the name.
- **Repeated text** is an artwork's `\frame(…){…}`, an optional id naming one text of it, its `style:` an
  object style (one applying none of fill, stroke or corner is 3280), its `text-style:` its text's
  starting style. Each use on each page composes its own copy inside the artwork's groups, so it may hold
  `\page-number`; it consumes no story, and an artwork frame without its own text refuses. A use in a
  text owner's text composes its copy where layout sets it, in that line's frame and scopes; layout
  composes again with each copy placed, and a copy whose text then moves its use is 3273. A use with text
  inside another artwork or in repeated text is 3019.
- **A use's body** is shown where a frame's text writes `\body`, as a scope that changes nothing; without
  a body nothing shows there, and `\body` inside a use's own body is unknown. There is no override of an
  artwork's parts.
- **Inputs.** A required input a use or bare decoration does not give is 3196 (also at `mask:` naming the
  artwork). Each use draws an instance with its values read where it is written, defaults for the rest,
  and its paint, wraps, text, outlines and size are those of that instance; equal values draw one
  instance. A wrong kind or a word its choice lacks is 3049; an unknown input is refused at its name; a
  value the artwork cannot use is refused as written there, at the value or the input's name. Uses in
  text or Lua (`doc.place{'cone', tone = 'amber'}`) give inputs alike and are edited in Source. A
  decoration entry may be a call with inputs and body, and takes no `x` or `y`.
- **Identity.** A use's text rows are `@page/artwork:k/leaf`, a decoration's `@page/artwork/leaf`:
  generated, read-only, held whole, exposed apart from editable stories; no geometry or provenance edits
  an artwork through a copy, and story and frame operations refuse them. `k` counts the artwork's uses
  on the page, those of the page's tree before those in text, which stand and paint in the order the
  text is read, whether written there or made by a call. In the editor a use is its node.
- **Editing.** The use inspector shows each input as this use writes it, the default as placeholder; a
  field replaces the value whole, goes after the last option or in a new list, or, emptied, removes it
  (and the parentheses with the last); each is one edit and one Undo step, proved first. Long values,
  uses in a book's other files and decorations' inputs are edited in Source. **Place on Page** writes
  `\name` at the end of the chosen page, with fields for required inputs.

[reusable-header](../examples/reusable-header.litryn) and [decorations](../examples/decorations.litryn)
use these forms.

## Tables

A `\table` is text like a list (LANGUAGE "Tables"): its cells are paragraphs of its text, composed,
shown and edited as the rest, each at its cell's width. A table resolves once against the thread's
narrowest column (equal columns round a unit apart), or a spanning table against its band's measure,
and paints from each column's left against that measure, continuing past a region's end.

- **Cells.** A cell's paragraphs take their measure narrowed by the column outside the cell and the
  cell's insets, their lines moved to the cell's edge. A row's cells stand side by side from its top:
  the composer rewinds to the row's top for each cell, ends the row at its deepest cell or least height,
  then moves centred or bottom-aligned cells down. An upright cell's split paragraph takes the cell's
  content as its lanes' area.
- **Rows are keep groups**: a row's paragraphs keep together and break from the next; header rows
  keep with the first body row, the last body row with the footer rows, a caption with the row
  beside it. A row that does not fit moves as a kept paragraph, to the last column one of its cells
  begins in; one no column holds stands past its column's foot. A cell spanning rows chains them
  into one group and makes its last row as deep as it reaches. A row that is a problem stands as a
  paragraph of its bytes, keeping with neither row beside it, and the cells spanning into it end
  above it.
- **Space at its edges** (LANGUAGE "Tables", "Built-in looks"). The host gives a table a space above
  and one below (`table_spaces`), apart from its cells' own: what the table or a style of its own
  writes (`litryn_table.spaces`, `spaced`), which its caption takes on the side where it stands; else,
  beside an edge that draws, above it what the paragraph there leaves of 6pt. The first is dropped at
  a region's top, the second is cut at a region's end.
- **Repeated rows.** The optimizer opens a body row continuing in another region below the header
  rows' extent and ends body rows above the footer rows' extent where another region follows,
  placing the table again from its keep group when that extent proves another
  ([Tables](PARAGRAPH_OPTIMIZATION.md#tables)). Row roles enter no plan key. A part whose row no
  column has room for with them stands without them (problem 3089). Each column's part paints as a
  table, header rows at a continuing part's top and footer rows below an earlier part, as lines of
  the publication (in PDF untagged pagination artifacts without links); the inspection holds a
  read-only band over each repetition (`EDIT_REPEATED`), so it takes no caret.
- **Turned cells** (`rotation`) are composed upright and turned in glyph geometry, never signed for
  reuse, and edited in place with each caret stop turned with its text
  ([turned cells](OUTPUT.md#turned-cells)). Half a turn stands each glyph at (start + end − x,
  top + bottom − y) of the cell's block. A quarter-turned cell's measure is its widest line set unbroken
  (each from a mandatory break to the next) at the least measure without overflow, plus its first
  indent, at least one unit, in the paragraph identity (word 14) and never position-free; its paragraphs
  break only at mandatory breaks, stack in the row from its top, and end its height as an upright cell
  would. Glyphs stand at (start + v, t + measure − u) turned to (0, −1) or (end − v, t + u) turned to
  (0, 1). Links, text rules and inline pictures turn with the line by whole quarter turns, exactly. A
  turned cell's split paragraph is set without lanes (3083). Lines that do not fit across their cell, a
  list in a turned cell, and a quarter-turned cell holding a footnote's mark or a drop cap, in a
  spanning table or in text with an object at a column's top or bottom are 3155.
- Balancing leaves a frame whose balanced lines would hold a table's lines as the flow placed them. The
  table's, rows' and cells' boxes and rules paint as paragraph boxes do, behind the text.

## Placement and pagination

### Paragraph flow

Every document's text, a paginate's continuation pages included, is set in frame columns by the
composer, thread order then column order (LANGUAGE §8). It decides each line's place once, by the
rules below; the [frame flow](#the-frame-flow) and every stage after it read that place. Warm and
cold runs give the same layout.

- **Breaks** start elements: the innermost element that sets `break-before` decides, an explicit `none`
  included, and its first paragraph alone takes it; a paginate's or the document's starts every
  paragraph no element sets it for; a table starts as its first row does (LANGUAGE "Breaks and sides").
  A break the position satisfies does nothing; otherwise it leaves the column, a frame or page break
  skipping the rest of that frame or page in thread order. The preceding after-space is consumed, then
  the break, then the before-space.
- **Spacing** is dropped at a column, frame or page top except after a page break and at a
  paginate's opening; no spacing crosses a column's end; a paragraph whose before-space fits but whose
  first line does not moves on without it; a list item's is judged at its marker; in the overset suffix
  spacing accumulates. Spacing values replace the defaults, zero included, and adjacent spacing adds.
  Leading is a minimum extent split 10:3 about the baseline, ties-even Q31.32; text is never clipped, and
  a positive leading rounding to zero refuses.
- **Keeps** inherit independently; `orphans` and `widows` are 2 where no style writes them, 0 or 1
  for none. A paragraph wholly in one region is exempt and the last demands no successor. The
  composer tries the current position. A widow is mended first by a *cut*: the paragraph's line that
  would start the run before the widow's late enough to leave it its lines starts the widow's region
  instead, so the run before ends early and the paragraph, not its group, is set again
  (`work.widow_cuts`); a paragraph's cuts only move earlier. Where the run before could not spare
  the lines and keep its own rule, and for orphans, keep-with-next and keep-together, the whole
  violating keep group moves monotonically through finite regions, recomposing at their widths,
  explicit breaks restricting destinations; a move clears the group's cuts. Orphans and widows stand
  aside where the region holds fewer lines than the rule asks (a path's one, a small frame's), for
  the widow after such a region's run, and, whichever region the short run is in, for a group that
  opens at its region's top with the next no taller, which would set no better there; the paragraph
  records what it does not keep (`unkept`), for composition warnings. Keep floors and cuts are
  placement: a position-free plan's key holds neither, its stored placement both, and a local edit's
  later paragraphs, placed from the cursor it leaves, restore with theirs. A group that opens its
  region and that no later region is tall enough for gives up one thing there
  (`litryn_optimizer_group_gives`), and is placed as if that had not been asked: the header and
  footer rows repeated in that part of its table (3089), then the keep before what does not fit,
  then its drop cap's lines; a line or a row that does not fit alone stands past its region's end
  (3091). What gave way is part of the paragraph's placement, so warm plans hold it. Missing
  destinations leave the rest overset; nothing restarts the suffix or invents paint.
- **Hyphens across regions**: a paragraph with `hyphenate-across` whose placed lines end at an
  automatic hyphen before a later column, frame or page (only before a page turn for `spread`, from
  `region_starts`) is composed again without that hyphen, a bounded number of times; its plan names
  the hyphens barred and is as position-free as another (PARAGRAPH_OPTIMIZATION "Ragged lines").
- **Balanced columns**: once the text's paragraphs are placed, the optimizer balances the frame holding
  the last line when it balances, has two or more columns and nothing is overset. An edit that leaves that
  frame's text standing where it stood takes its balanced places as they are
  (PARAGRAPH_OPTIMIZATION "Owned selected-plan reuse"). Its columns share one measure (the
  column width rounded once), so balancing re-places the selected lines and never re-breaks them: a
  trial is the loop's own placement, each column cut to the trial extent, all rules applying, from the
  cursor entering the keep group that holds the frame's first line or, where that stands below notes
  carried into the frame, from the column before the frame, so that columns of the trial's extent take
  them; it fails when a line ends past the
  frame or an earlier line moves. A threshold scan finds the least extent (each trial records the
  least extent above it at which some test would change), starting at the tallest line or the lines'
  total over the columns; past one that splits a footnote between the columns it goes on, to the
  first splitting none or the frame's own, and takes the least of those splitting the fewest. It
  enters no plan key; the layout key holds each frame's flag. The plan states the extent, at which
  the balanced columns' footnote areas end. The page count is unchanged.
- **Split paragraphs**: lines take the lane's measure in every column, so breaks do not depend on
  position; they are placed in lanes at the least band height, each lane taking lines while they fit,
  the rest split again at the next column's top. Each line carries its lane's box and a paragraph box
  paints across the column. Lanes, gutter and lane measure are in the paragraph identity.
- **Spanning paragraphs**: regions are bands made as composition proceeds, the default continuation a
  pure function of (frame, top, class). A paragraph of another class closes the band: a band of columns
  is balanced over its own regions, a span band ends below its lines, and the list is made again below.
  A note carried there goes on in the closed band's later columns, at the height it closed at, then
  below.
  Keep groups end at a class change. A spanning paragraph takes its span's measure and the exact search,
  keeping its before-space below another band. Span columns, edge and measure are in the identity
  (words 12 and 13); no plan knows the bands, so an edit walks from run to run
  (PARAGRAPH_OPTIMIZATION "Owned selected-plan reuse").
- **Baseline grid**: an aligned line's baseline moves down to the first grid line at most 2^-16 inch
  above it, never above its region's top (`litryn_layout_grid_place`, from the region's grid origin),
  increment and start rounded once. Tables, lines beside a drop cap after its first, a marker's line and
  the overset suffix are not aligned. The grid is in the identity (words 11 to 13); a kept plan shifts
  only by whole increments, else it replays.
- **Frame alignment and first baseline.** `vertical-align` moves a frame's lines once, in the frame
  flow, and no consumer moves them again; the column boxes stay. The flow asks the layout of each
  aligned frame whether its lines may move (`litryn_publishing_flow_plan.may_move`); where they may
  not, its columns are set at the top and the option stands in. `first-baseline` is composition:
  a column's first line may stand above its top; hit regions, cells and gap placements stop at the
  column's top. With `ascent`, the default, a column's first line drops
  its own extra leading (`first_floors`, per paragraph, in the reuse key; TEXT_COMPOSITION "Line
  geometry"), so every body column's first baseline stands alike; column balance bounds its search
  below by the most any band's first lines rise.

The finite-region optimizer selects widths jointly with candidate height and flow state, with a
complete-path oracle, keeping virtual overset lines and verifying them on replay. One measure throughout
takes the uniform search and places its path exactly; differing measures take the flow search.
Overset is line-based. No guess-and-clip route exists.

### The frame flow

`litryn_publishing_flow_build` (`src/pagination_flow.c`) puts a story's lines on its pages from what
the composition says of each (`litryn_publishing_flow_plan.position_at`): its column of the thread,
how far below that column's top it starts, the stretch it may use beside a wrap or in a shape, and
its lane. A list's marker says only how many lines on the line it marks stands: their baselines agree.

- **Columns.** One for each column of the thread's frames or, with spans, for each region the
  composition made of them; then one for each footnote area, at its column's foot
  (`area_of`, `reserve`), a balanced column's at its extent. The columns of the text's lines never
  descend, so a column's lines are found by bisecting from where they were. Lines are indivisible;
  those that no column holds come last and are overset, never clipped.
- **Reading a line.** `litryn_publishing_flow_line_at` adds the column's page coordinates, once, and
  how far its frame's alignment or an object at its column's edge moved it. Nothing is held for a
  line.
- **Alignment and auto-size.** A frame's own columns say how far its lines move, a centred or bottom
  frame's all alike and a justified one's by their number (`align_columns`), and how tall its text
  stands. A frame whose columns hold what they held keeps its moves unread.
  A growing frame measures from its fixed edge in either direction, even above the sheet. A frame
  without a `width` is set once in the room there is for a line, and is then as wide as its widest
  line (`src/publishing_frame_fit.c`).
  When a top object moves ahead of the preceding text, its space below becomes an interior
  gap. Compose and move against the same capacity before measuring the final height, so the
  last paragraph's spacing cannot cut that gap short or push the object out of the frame.
- **Objects at a column's top and foot** (LANGUAGE "Anchored objects"). Composition sets them where
  they are written, so that a column holds an object and the line it keeps with; the flow then moves
  each to its edge and the column's other lines past it (`edge_moves`), in the columns whose lines
  changed. Every line was broken for the room it had where it was set, so one so moved must be clear
  of wraps and shapes there, where it goes and between (`litryn_publishing_flow_plan.clear_at`).
  Where one is not, the flow names the object (`barred`) and the text is set again, as if no wrap
  reached it or, in a shaped frame or on a path, with such objects at their anchor lines.
- **After an edit.** With the last flow and the runs of lines composed or moved since
  (`litryn_publishing_flow_request.previous`, `.changed`), only the columns such a run ends in, or
  holds the end of, look for their lines (`sought`). The flow then states the lines that do not stand
  where the last one's did (`line_changes`): a line outside them has its place, whatever its number.
  Under verify the flow is also made without the last one, and both must hold the same lines alike.

It refuses a plan whose columns, regions or areas are not the thread's or are out of order. It decides
no rule of layout a second time: that every text stands as a reader should see it is a test's claim,
made without those rules (`tests/layout_checks.h`).

### Objects in text

- **Anchored objects** (LANGUAGE "Anchored objects"): an object in its line is one box of its line's
  text, its bottom on the baseline; at `top` or `bottom` it paints at the top or foot of the column
  holding its anchor line (the line written after it), keeping with it, both moving on together and
  leaving the column short; at `outside` or `inside` it is a margin note, taking no extent, painting
  one gutter from its frame's columns, its top at its anchor line's, stacked below earlier notes;
  at `free` it takes no extent either and paints from the left edge of its anchor line's column and
  that line's top, its `x` and `y` and its wrap with it. A margin note or free object written after
  text of its paragraph is an object of that line with an empty cell, read as a combining mark by
  the line breaker. One with `span:` stands across its frame's columns. The plan
  carries every line's place and each object's. What it refuses is
  [LANGUAGE's](LANGUAGE.md#anchored-objects).
- **Text wrap** reaches text from every drawn shape, image, group and artwork use in a page's tree, its
  groups, artworks and decorations, by its box or, for shapes and groups of them, its outline. What a
  wrap refuses, and what refuses beside one, is [LANGUAGE's](LANGUAGE.md#text-wrap). A text's own
  objects with a wrap are placed by the composer as it sets the text around them
  ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#objects-with-a-wrap)); pagination, semantics and
  paint read their boxes from the layout (`litryn_text_layout_object`). One stands apart from its
  line, which a wrap may have sent to another page: it paints inside the scope of the frame it stands
  in, and is read where its line is. One whose wrap reaches another text's column becomes a row of the
  graph (`litryn_publishing_anchor_wrap`), which stands it there for every text of the publication's
  next composition (`compile_once` in `app/publication_compile.c`).
- **Maths** is one object of its line: `\( … \)`'s box is its layout's in its maths face, its line
  grows to hold it, and inline maths longer than its line breaks after a relation or binary operator,
  each piece cut from the one layout. An `\equation` is a paragraph of its own, standing in its column
  (a note's or item's column inside one) where its `align` or the text round it says, else in the
  centre, its number ending at the column's end. Generated text
  reading a title sets its maths again. Neither paints beyond its glyphs and rules
  ([TEXT_COMPOSITION](TEXT_COMPOSITION.md#maths)).

### Figures and placed images

A figure follows text and can have a caption, id and number; an `\image` is a page-tree child with
exact geometry and no caption. The inspector says which ("Follows text in story X", "Stays on page P
(page N of F)"); neither converts to the other, since that would invent geometry or discard caption,
id and references.

A figure without a picture keeps its semantic entry and counter. Its caption, if present, is
an ordinary editable caption. No object paragraph or artwork is manufactured. The graph warns
once at the figure (4601), or evaluation at the call that produced it.

A figure's picture may be a group whose box is the figure's
(`\group(width:, height:, fit:, content-align:, clip: bounds, alt:){\image("file")}`, or
`{\name}` painting an artwork from the box's top-left), or a bare `\image` or artwork use at its
natural size or scaled in proportion by one length. Its layout size is that `width` and `height`, else
the picture's natural size (read again when other bytes are supplied under the path; a retained
story's key holds each file's natural size). A caption before the picture is set above it and after
below, read in that order in tagged PDF. The figure and caption are one keep group; the object
paragraph takes no caret (selection reaches it through the Outline or source). The inspector writes a
figure's width, height, alternative text and paints on its picture, and its anchor, alignment, span
and first id on the figure, as [an object in text](EDITOR_APP.md#objects-in-text) takes its options;
an existing id changes only through Rename id.

### Page geometry and paper

The publishing graph owns paper and body geometry: it validates a page producer's exact absolute
lengths and resolves occurrences; `document_config` dispatches only `style`, `composition` and
`reading-order`. Neither uses fonts, layout, editing, Lua or browser state, and hosts consume the
graph's values without reparsing. Contextual units, ratios, references, Lua and unknown names refuse
in page geometry, even when zero or cancelled; invalid explicit geometry never selects a fallback.
Absolute expressions reuse the [exact evaluator](#values-and-quantities). Below the graph,
`litryn_page_spec` and `litryn_page_box` hold one page's exact values and native box.

At the native boundary the six values are materialized once (Q31.32 ties-even) and body endpoints and
capacities derived with checked arithmetic; a degenerate native rectangle refuses even when exact
values were positive. A frame's column boxes are exact rational edges rounded once, absolute
boundaries rather than accumulated widths, materialized when the graph is built
(`litryn_publishing_column_edges_at`); collapsed columns and overflow refuse without partial geometry.
Display capture owns a source-free descriptor per page and translates copied positions by the body
origin once; advances, ratios and identities are unchanged. Pages keep fixed paper dimensions; flow
consumed, blank or overfull status and capacity are separate, and overflow stays visible. Detached
readers copy the same descriptors (the packet's page table, [OUTPUT](OUTPUT.md#inspection)): blank
hit cells span the body, gap intervals are bounded by the body edges (a margin is never free body
space), text overhang is not clipped, and geometry never creates edit permission. A changed page
specification creates a fresh complete publication; no old stop or CSS transform substitutes for
rebuilding. Oracles: independent rational/native expectations, equal-body translation and
changed-body reflow, with asymmetric margins, blanks and gaps, bidi and clusters.

### The space between paragraphs

[Line geometry](TEXT_COMPOSITION.md#line-geometry) asks a paragraph's space before and after where it
is read: an optional synchronous `space` callback returns both, neither negative; NULL is none and no
call. A paragraph's first line starts `before` below its outer start, and it ends `after` below its
last. There is no margin collapse or trimming: neighbours' gap is `after + before`. Empty text
paragraphs keep their strut lines; hard breaks and display-only lines stay inside their paragraph.
Frames place paragraphs themselves; positions on one axis from zero are summed by a stack
(`litryn_pagination_stack_next`, `litryn_pagination_extent`), which only the frameless pagination and
its geometry use. Negative space is `LITRYN_LINE_GEOMETRY_INVALID_SPACE`, overflow
`LITRYN_ERROR_LIMIT`.
`tests/test_paragraph_space.c` covers placement, empty and hard-break lines, mixed metrics, overflow,
callback failure and locality at 0, 100 and 1000 unrelated paragraphs.

### Fixed-extent pagination

`litryn::pagination` (`litryn_pagination_build(allocator, request, report)`) partitions the lines
of a composition into pages of `page_block_extent > 0`. It is reached only by `litryn_text_layout` without
frames, which no document route takes: document text is placed by the [frame flow](#paragraph-flow).
It has no columns, never balances, refuses a split or spanning paragraph, located, and places no line
on a grid. Spacing is never trimmed or collapsed, so explicit spacing may produce blank pages. From
flow start S and root extent E, the nominal end is `N = S + min(extent, E − S)`; if N cuts a line
`[L, R)` (`L < N < R`) the page ends at L, or, when L = S, at R as one overfull page holding that line
alone. Lines are translated to page-local coordinates once. Results borrow the layout and chain; each
page holds its line range, flow interval, `block_extent`, `blank` and `overfull`. Validation
(complete ordered partition, checked arithmetic) measures every line and
precedes allocation; malformed topology or nonpositive capacity is `LITRYN_ERROR_INVALID_ARGUMENT`,
overflow `LITRYN_ERROR_LIMIT`. Work is O(paragraphs + lines + pages) with one monotone cursor; page
storage grows geometrically with checked limits. `python3 tools/validate.py pagination` runs
synthetic and real-chain tests against an independent boundary oracle. Its pages and lines feed
[glyph geometry](TEXT_COMPOSITION.md#glyph-geometry) without repagination; keeps, breaks, columns,
notes and margins are the frame flow's.

## Values and quantities

The value forms, units and arithmetic a user writes are [LANGUAGE](LANGUAGE.md) §12 "Values" and
"Records and lines"; which kinds each property admits is the [value matrix](VALUE_MATRIX.md). This
section owns the engine's exact values and the rules of shared values.

**Lua computes Litryn values; Lua does not define them.** Units and their algebra are immutable
native facts: no unit registry, startup initialization or dependency, and neither modules nor Lua
can redefine a unit. One value system serves typography, spacing, figure sizes, page geometry and
isolated Lua; consumers use typed values, not unit parsers of their own.

### Exact values

The private C17 runtime in `src/quantity.c` (`quantity.h`) evaluates a selected pure authored expression
into an exact Scalar, Length (absolute inches plus an em coefficient), Ratio or Angle (rational degrees,
counter-clockwise); it resolves no property, symbol, style or Lua and does no layout. Each coefficient
is a sign, an unsigned 64-bit numerator and a positive unsigned 64-bit denominator in lowest terms (zero
is nonnegative 0/1); no floating point, locale, epsilon or rounding takes part. `1em` is a Length with
absolute zero; `%` a Ratio; `pt` the DTP point, 1/72 inch; `pc` 1/6; `cm` 50/127; `mm` 5/127; `deg` an
Angle. Units are case-sensitive: unknown names (`px`, `dd`, `cc`, `sp`, `q`, `Q`, …) are `UNKNOWN_UNIT`,
and `ex`, `ch`, `rem`, `lh`, `rlh`, `vw`, `vh`, `vmin`, `vmax` `CONTEXTUAL_UNIT_UNSUPPORTED`, their
syntax valid.

**Outcomes.** LANGUAGE §12 states the arithmetic. Every pair it does not define is `TYPE_ERROR` (Scalar
+ Ratio, Length ± Ratio, Length × Length, Ratio × Ratio or Ratio / Ratio, Scalar / Length, Angle ±
Scalar, Angle × Angle, Ratio × Angle); Length / Length is a Scalar only for proportional absolute/em
pairs, else `CONTEXT_REQUIRED`, checked without overflowing cross-products; Angle / Angle is a Scalar;
an identically zero divisor is `DIVIDE_BY_ZERO`. Each node's reduced coefficients must fit 64 bits,
else `OVERFLOW` even if a later node would cancel it; nothing underflows to zero. Operands go left to
right, and the first non-success stops. Nonnumeric values are `INVALID_VALUE`; only `EVALUATED` supplies
a value, distinct from operational `litryn_result` errors. Equality checks kind and canonical
coefficients (`72pt` equals `1in`; 1/2 never equals 50%); ordering across kinds is `TYPE_ERROR`, Lengths
with different em coefficients `CONTEXT_REQUIRED`. Only an angle's field takes an Angle, and nothing
else.

**Literals** decode through a fixed 256-bit scratch, counting trailing zeroes, which covers every
representable result; `litryn_quantity_decimal` exposes that decoder so explicit construction and
literals agree. The checked boundary also constructs, negates and combines bounded values; invalid
encodings are operational errors leaving outputs unchanged. Evaluation borrows the authored result and
validates its SourceId, revision and length; a result keeps its authored identity, handle, origin and
source entry and copies no text. Traversal is iterative over a caller-allocated frame vector; output is
untouched on operational failure, and unrelated content does not change work or allocations (witness: up
to 8191 nodes beside 0, 100 and 1000 unrelated paragraphs).

**Materialization.** `litryn_quantity_resolve_em` resolves em against an absolute basis (zero em, or
`OVERFLOW` or `CONTEXT_REQUIRED`); the [typography resolver](TEXT_COMPOSITION.md#typography-requests)
uses it for font size and requires a positive result. Layout materializes lengths once to Q31.32
inches, nearest/ties-even ([TEXT_COMPOSITION](TEXT_COMPOSITION.md#flow)); the rational form is no
renderer ABI, and justification capacities are layout policy, not arithmetic. The
[Lua adapter](SCRIPTING.md#exact-native-quantities) exchanges values as immutable userdata, a Lua number
meeting a length first becoming its nearest nine-digit decimal (`doc.decimal("0.1", "in")` reads digits
exactly); nothing here executes Lua.

### Shared values

`\let(name: value)` is a root declaration naming one value read by name or in arithmetic wherever
the reading field admits its kind. Declaration order does not matter; a value takes any name but a
word of an option reading its kind (3272); a library's values read as `house.margin` and read only
that library's. Nothing here measures: a shared value is known before layout and is not a
constraint.

- **Kinds.** A value is the kind its expression evaluates to, and the reading field's
  [admission](VALUE_MATRIX.md) applies to the result as if written there (a Length in `opacity:` or a
  negative `width:` refuses, naming the kind or sign). A value holding `em` or `%` keeps it
  unresolved; the reading field supplies its basis (`font-size` against the parent size, `opacity`
  against the finished object's alpha); geometry refuses it, naming the missing context.
- **Strings, records and lists.** A string or number written as a command in text, `\edition`, is
  generated read-only text; with options or a body, or naming another kind, it is refused where
  written. `name.field` reads a record's field where a value belongs (a number, colour, line or
  string, a library's too, `house.card.width`), evaluated where read and counted as a read of the
  record; a missing field or a field of a non-record is 3173; a value and a `\use` library sharing a
  name is 3168; a field reading itself is the cycle 3030. A record whose parts are all a line's is a
  line. Strings hold any number of bytes. Shared values lists strings, records and lists as written,
  each editable there.
- **Colours** (each its ink and the sRGB previewing it, [OUTPUT](OUTPUT.md#print-colour)): sRGB
  channels whole numbers 0 to 255, or `#` and six digits; CMYK in the document's `cmyk-profile` (device CMYK without) and
  `(gray: p)`, each share 0% to 100% in whole hundredths, a finer one refused rather than rounded;
  Lab under D50, L 0 to 100, a and b −128 to 127, in whole hundredths; a spot ink, its name 1 to 127
  bytes of UTF-8 without NUL (PDF's limit for the name its separation is written as), neither `All` nor `None`, its CMYK fallback required, each name once in
  the document (another fallback refused where read; across libraries 3195 at the `\use`); the
  built-in `black` (K100), `white`, `paper` and `registration`, names no `\let` takes. The graph lists
  the spot inks where the document reads each first, a library's at its `\use`; a colour names its ink by
  a digest of the name and fallback, never by a place in that list, so what is kept past a graph
  holds no number of it. Of two inks with one digest the first read is the document's, and the other
  is refused where read, as another fallback of a name is.
  `\tint(colour, amount:)` takes that share of the ink: each channel of grey and CMYK, a spot's or
  registration's tint (a spot's tint stays that ink), Lab moved that share from white, sRGB that
  share over white; any exact amount, computed exactly and rounded once (shares and Lab to the
  nearest hundredth, halves away from zero; sRGB channels to the nearest whole, halves up), so a
  tint of `(gray: 60%)` at 50% is grey 30%, previewed 179. A tint of built-in black or white is a
  colour of its own (and does not overprint). A colour where a number belongs is 3060; a colour
  written wrongly 3059 at the wrong part. A library's styles take every colour; Lua takes sRGB records
  only.
- **Gradients**: `\linear-gradient([...], angle:)` (at most a full turn either way, counter-clockwise
  from pointing right) and `\radial-gradient([...])` over two or more colours evenly spaced or every
  stop an `(at:, paint:)` record in order; written wrongly, 3061. A gradient spans its shape's box
  (a linear one side to side along its angle, a radial one centre to corners), holding its end colours
  beyond. On a line it spans the box the line paints (its ends with their caps: butt half its width to
  either side, square as far again along it, round half its width all round; an outline's bounds grown
  by half its width centred, its width outside, none inside), decided for both writers by
  `litryn_text_svg_stroke_span`; four gradient edges alike are the whole stroke; a table's rules span
  the table's part on its frame. Text's colour spans its frame, and text lines take one; a
  text-stroke, a library's text line and Lua's text-stroke take none (refused at the option). Stops
  share one colour space, as a PDF shading does: sRGB if any stop is (grey, black-only CMYK and
  registration taken as their previews); else Lab; else tints of one spot ink or of registration;
  else CMYK (grey as its black) or grey; built-in `black`, `white` and `paper` take the others'
  space. Any other mix is 3061 at the first stop in another space. PDF writes an axial or radial
  shading in that space with the stops' exact components (a stroke's through a shading pattern in a
  form of its own whose `/BBox` is its path's control box widened by the stroke's reach and an inch);
  SVG a gradient of the previews.
- **Outlines.** A geometry call is an outline value ([Geometry values](#geometry-values-and-clipping)),
  its lengths exact and free to read shared values; where a number belongs it is 3035.
- **Refusals** are located at the bytes that own them, refuse the whole graph and keep source: an
  unknown name at the name, a cycle at the first declaration reached in it, a kind or arithmetic
  without result and overflow at the expression, a non-numeric expression at the value. Every value
  resolves whether or not anything reads it; there is no ceiling on their number.
- **The dependency graph.** Each name read is recorded with its bytes; the inspector's explanations
  and the [retention keys](#what-a-shared-value-invalidates) read that one graph.

## Publication

### Authoritative model

Source owns declarations, Content and their order. Immutable graph snapshots derive from the current
SourceId and revision; they are no second document and are not kept as editable state. Identifiers are
authored, of any length, never positions or capabilities. The graph admits page producers, stories,
frames, the page tree, styles, artworks and one resource row per file images name; a paginate's text is
a story with its id that no frame may read. Lengths are exact context-free values, never coerced from
text, Lua or a relative unit. One optional root Lua setup is admitted; parsing and graph queries never
run it, mutate source or confer visual authority.

**Checked commands** name the SourceId, expected revision, object and field and make minimal edits
against exact origins; the native coordinator reserves and commits the whole edit and history batch,
and neither pointer feedback nor a derived graph writes source. Comments inside a replaced expression
refuse; others stay. No record is reserialized, and every planner checks the new source length cannot
wrap. UI lengths are exact decimal or fractional inches. A submission captures a complete intention
before the source barrier, refuses superseded source and never retries itself.

- **Frames** (operations 26 to 28): geometry fields with identical receipt replay, exact no-op and shared
  Undo, all validated before staging, a combined resize committed once. Thread order takes a permutation
  of all the story's frames (missing, duplicate, foreign or stale ones refuse; an unplaced story accepts
  the empty no-op) and rewrites only `through:`. Creation inserts one compact record at the end of its
  page's body, spliced into the thread after `after` (empty for the head); Duplicate copies properties
  with a fresh id; deletion takes the record and its own comments and reconnects the thread. New ids use
  the core name rules and the parser's comment scanner, two private dependencies the module check makes
  explicit.
- **Story composition** (operation 25) writes one field of the `\block` wrapping a story's text, or
  wraps it, without Lua consent; it is never a budget fallback.
- **Styles.** The Styles dock applies or resets a story's text style (operation 31) and applies a
  named style to the current selection (operation 32) under a scoped source, Unicode and footprint proof;
  missing declarations, collapsed, generated or stale selections and unproved ranges refuse. A paragraph
  style goes on one fully selected paragraph as one checked scope round its exact bytes, or replaces only
  the reference of a scope holding exactly that paragraph (equal names a no-op); partial or several
  paragraphs, interior comments, generated calls and unproved boundaries refuse, and scope metadata is
  no authority. **Edit Style** edits a declaration's options apart from its references: Reset removes only
  that option, comments and spelling stay, a comment inside a changed value refuses, an equal declared
  value is a no-op and an equal inherited one a local override; family and language are literal UTF-8
  the owner quotes, sizes points, composition parts exact Ratios (setting a part of an absent range adds
  the record with it). An unavailable family is a render failure with source intact; a render failure
  never rolls back acknowledged source.

### Selected-story paint production

`text_layout.frames` composes a story with its authored or default composition in its thread's
columns, with real candidate metrics in finite-region search and declared spacing as a resolved
per-paragraph array. Composition gives each line its column and its place there, and
[the frame flow](#the-frame-flow) reads them; a variable-width thread needs real per-line measures. Glyph
and display owners keep composition identity in page and page-tree order; detached capture keeps reading
order, page boxes, mappings, resources and an explicit overset result. Reuse takes exact paragraph plans (in
one measure the incoming cursor and frame heights are not in the key,
[PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md)) and replays them against current owners with fresh
mappings; omitting the store is the cold route. `composer: line` evaluates real next-line candidates with
all typography on; neither composer is a budget fallback.

**Evaluation.** The native evaluation service selects one story from the exact graph, source and owner;
root setup and document defaults apply, only that story is traversed, and stories share no mutable Lua
environment. The presentation owner stages source, frame, inspection, interaction and output together,
discarding all on failure; a selected-story envelope names its story and overset state and is no
publication.

**Complete publication.** A private owner evaluates and captures every story, owns the immutable
children and the combined scene, and keeps one exact source copy; each child must match the original
source and body, the publication and the common font owner. Lines follow page and paint order, reading
order stays story order; namespaces map global to child explicitly, overlapping targets stay ambiguous
and cross-story ranges refuse. Stories share allowances and one allocator charges retained and scratch
storage; failure releases every partial owner, keeps the previous publication and never commits source
or history; production needs the trust gate. The scene emits the page set once with one outline
dictionary, every child line once; no source command or markup enters the SVG.

**Retained story results.** With plan reuse a session keeps each story's evaluated and captured
result (`litryn_story_store`, a quarter of the publication storage unless set; one that does not fit
is recomputed), reused only when everything it reads is the same: byte for byte its key, which holds
its declaration, the pages and frames it stands on ([A text's own pages](#a-texts-own-pages)) and
the values and files its bytes name, and what all stories share: every other root declaration (less
what a style gives text), fonts, resources, library digests, the baseline and the registration
allowance. What a declared style gives text is its text, paragraph, composition and box properties
with the values those name, and is compared style by style: a key lists those its story was made
from (`litryn_story_key.styles`), so a change of one leaves every other story's result standing.
Which elements a style applies to, what it builds on and how it numbers are shared, as is all of a
style in which an object looked for a property of its own, of a library's, of those the document is
set in, and of one an option names though it gives that element nothing: no story is made from it
until it does. What else any text may read but few do is held once for a composition
(`litryn_story_inputs`, `app/story_inputs.c`), compared once, and a key says which of it its story
reads (`litryn_story_key.reads`): what every style gives text, where a call of it stands as its bytes,
refused for what one may have given it (a box in a box); every shared value and whether the
document's Lua is trusted, where the text may show a name (LANGUAGE §12); every file's size, where a
command ran for it; and of the semantic index all of it, the document's title and every id, once the
text holds `\ref`, `\contents` or `\link` or a command ran for it, else its own entries. No key
holds a byte of the index: its [numbers](#the-semantic-index-by-chunk) say whether two of them read
the same, for one story or whole (`litryn_semantic_numbers_read_same`). What a repeated text reads
of its page is in no key ([Copies of repeated texts](#copies-of-repeated-texts)). The text between
the braces of a header, footer or artwork frame enters only the key of its story. Its placement,
option names and braces remain shared. Blanks round a declaration are no input.

A result that cannot be replayed whole still serves: its story's next evaluation is made from it.
For that it holds the authored result it was made from, so what changed in the text since is read
from that and the present one, whatever was edited between ([Realization by
chunk](#realization-by-chunk)). A change to the pages or frames of the story itself replays nothing
whole, but keeps its last result as a source of proven pages and lines. Reuse replays the cold
accounting, so admission is identical, and the problems standing in its text and what its layout
warns of, each at the place where its source now stands; a retained result grants nothing, and
acting on a story re-evaluates it first, which must paint identically.
`litryn.publication_locality.*` and `litryn.editor_flow_plan_reuse` hold warm publications
byte-equal to cold.

A story for which a command's Lua ran is kept as any other is: that Lua reads its call's options and
body, its file's helpers and what it names to the document's constructors, all inputs above. Only
where one of a document's totals is limited ([Budgets](SCRIPTING.md#budgets-errors-and-costs)) and
one of its commands makes text is nothing kept, as a result taken would not count its calls.

**Live session.** The session prepares a selected story by stable id at the expected revision
through the trust gate, generation, candidate and adopt slots and one journal
([EDITOR_APP](EDITOR_APP.md#publishing-graph)); failed preparation keeps the last good owner, and
complete preparation never selects a story. Direct story text uses an explicit DIRECT_STORY
capability from the original graph and evaluated scope; a same-byte Source is not the owner,
generated and repeated output have no direct target, and planning capabilities supply no caret by
themselves. Copy and Cut extract plain UTF-8 (a line for each paragraph, U+000B for a line break,
objects and maths passed over) and the [copied source](EDITING.md#copied-source) from a current
selection in one story, and refuse stale, cross-story or generated ranges; Cut revalidates after
the clipboard write and submits one checked deletion. Shift+Enter writes a line break.

### A text's own pages

A text is composed, shown and edited on its own pages alone, numbered from the first of them: a
paginate's on the pages it needs, a story's on those its frames are on, a header's copy on one. A
page that comes, goes or changes elsewhere then changes no number the text holds and nothing its key
names, so its result stands; the pages in view ask it for those of its own alone.

- **Where a text stands** (`litryn_text_stand`, `src/publishing_text.h`) is two short lists of runs,
  each the text's numbers and the publication's from which they count. Its pages are those of its
  flow and of its written frames, in page order; its frames are in the order the text runs through
  them. A paginate has one run of pages but where a `\page` stands between two of them. The
  publication makes each text's when its graph is resolved, holds it as long as the scene, and keeps
  it with the serialized pieces, so that a text that moved is known.
- **The graph a text is composed on** (`litryn_publishing_text_view`) is the publication's as that
  text sees it: its pages and frames alone, itself the one story, and of the objects standing in text
  its own. It borrows every table and turns a number where one is asked, so no table is copied for a
  text. Whoever composes a text, goes on with a stopped one or completes its later pages holds a view
  for that call; no result keeps one.
- **What a page is by its place in the publication** is read from the page's row and never worked out
  from the number a text gives it: its side (`align: outside`, `binding:`, a margin note), its label
  and its paper. So is what stands on it for a text to go round, which another text may hold: the
  wraps reaching a column are the publication's for the page it stands on.
- **The two numbers are two types.** A page or frame as a text numbers it is a `litryn_text_page` or
  `litryn_text_frame`, and a plain number is the publication's, so code that takes one for the other
  does not compile. The records of a display, its boxes, lines, cells and regions, hold the text's
  own; the scene, the paint, the packet and Problems turn them where they read them.
- **A text's key** names the pages it stands on (their side, size and margins), its frames and the
  wraps reaching them in its own numbers, and of the rest of the publication the size of its first
  page alone, which gives the measure of a line that no frame has room for.

`litryn.page_geometry` holds every answer of a view to the whole graph's, for flows, pages written in
a text, frames out of page order and repeated text. `litryn.publication_text_pages` counts the texts
that pages added, removed or changed make again, on both sides of a spread, before, between and after
texts, and holds every edit to a new session's.

### Copies of repeated texts

Each written text has one story in the document and in the
[semantic index](#the-semantic-index-by-chunk). The stories table holds
`written_story_count` definitions. Each has two independent properties. A story outside
reading order contributes no numbers to the body, outline or running heads. A repeated
story starts its own counters. A header, footer or artwork frame has both properties.
An unplaced story can be outside reading order without repeating.

All stories inherit the [document style](LANGUAGE.md#the-inheritance-rule). For example,
the document’s leading reaches the body, artwork and both margins. A style on one of
these texts can set its own leading without changing the others.

A frame refers to its story by number. Its copies can have different widths, pages, input
values and answers to page questions. For layout, `litryn_publishing_story_at` takes one
of `story_count` occurrence numbers. The first `single_story_count` refer to the stories
that do not repeat. Each further number identifies a copy. The view's `written` selects
the definition and its semantic entries, even across uses with different inputs. A change
to the text reaches all its copies. The copy itself contributes no entry to the index.

- **What a text asks of its page** is recorded while a copy is made, with the page's answers
  (`litryn_page_asked`, `src/page_answers.h`): the page's label (`\page-number`), the last page's
  (`\page-count`), or a heading of a kind that is current there (a [running
  head](LANGUAGE.md#numbering-logical-order-and-the-outline)), its text and the reach of its number.
  Nothing else in a text can tell which page it is on, but for the side, which its row in the graph
  has. A command asks for the label only where its Lua uses the page's number.
- **A result stands on every page that answers alike.** So a text that asks nothing is composed once
  for all pages alike, a running head once a chapter, and a text with the page's number once a page.
  A result is named by its text's number and the answers and compared whole when found.
- **Which result each page shows** is one sequence of the [chunk
  driver](#what-changed-between-two-results), a row a page (`litryn_copies`, `app/native_copies.c`),
  whatever the texts are: headers, footers, an artwork's own words. A row names its texts and holds
  their results and nothing of its place: the page comes from where it stands in the sequence. A page
  added or taken away then moves the rows after it as they are, and only a page one of whose texts
  is answered otherwise is made again.
- **A composition makes its sequence from the last one's**, the first of a document from none, by the
  same steps: it reads each page's answers, and a page whose texts have a result standing for them
  takes it from the last sequence, from those the compile's earlier compositions left, or from what
  this one has made. Only where none stands is a copy composed.
- **Only for a page wanted exact is a copy composed** ([Pending pages](#pending-pages)): a letter
  typed in a header composes the copies in view, and the other pages are pending until the completion
  asks for them. The first result of a text is composed at once wherever its page is, since it says
  what the text asks and what is wrong in it.

A copy not made yet is a story without lines, objects or targets in the scene, the packet and the
snapshot, so targets are numbered apart until it is; whoever keeps a place in the text across a
completion names its story and the target within it. A copy never grants an edit of its own: a header
is edited through whichever copy the person is in, and words of it selected in Source take a format
once, however many pages show them.

Under verify every page taken is made again alone and must show the same results.
`litryn.publication_text_pages` counts the copies that a page added, a changed label, another chapter
and an edited header compose; `running_heads_follow_edits` and `running_heads_by_owner`
(`litryn.publication_locality.*`) hold the answers through edits that move headings and pages, and
`litryn.publication_copies_allocation` refuses each allocation of a header's edit, of its completion
and of a page added in turn.

### Scoped publication snapshot

The complete publication serializes HTML snapshot 8: one exact source, one native query packet and
one page set, and what is told of each text scoped by its story's id and evaluation identity. An
update carries of it what staging and editing the pages read, and its publication answers for
the rest when somebody looks into it ([Update transport](#update-transport)). A selected story's
snapshot (`selected`) is of that text alone and always whole. The inspector
validates each story's records and reads them by story; overlapping mapping
ranges refuse before traversal. Targets and components are numbered over all the texts in scene
story order, which never substitutes for the
child's source proof; edit, reveal and format requests resolve global ids to that proof, and
cross-story ranges refuse. The owner copies story ids and source and stages packet, SVG and HTML
under its allowance; a failure keeps the previous output. Post-edit relocation maps only admitted
stops into the current scene; unplaced or ambiguous endpoints get no caret, and a multi-story
publication never guesses which story to edit.

Each publication puts its inspection and editing index together from its texts' own, run by run. A
run (`litryn_line_run`) is lines of one text in one frame whose reading orders follow one another;
a text's indexes list each page's runs, and the scene places each on the page its frame stands on,
in paint order, with the segments of the text's two indexes that hold its lines, or ranges of
them, under new bases. No line, cell or region is read for it, whatever stands beside what on a
page, and nothing of it is kept from one publication to the next: a run costs a visit. Each text's
index then releases its query structures and keeps its descriptors
(`litryn_native_edit_release_queries`): ranges are proved once on the publication's index.

### Canvas, capacity and order

- **Object controls** are a temporary SVG overlay over native page coordinates with no text geometry
  or source authority: drag inside a frame to move, its lower-right handle to resize; arrows move
  and Alt+arrows resize by 1/64 inch, with Shift 1/8 inch; each is written in whole steps of the
  call's unit ([lengths written](#source-ownership-and-editing)); numeric fields keep any exact
  fraction; Escape cancels. A gesture captures document,
  revision, publication and graph, has one pointer, and submits one checked transaction on release;
  nothing changes during motion. Source, graph or document replacement retires the controls and any
  pending gesture; a read never does (a press's own, the selection's typography read once typing
  rests): a press starts and the gesture goes on through it, and its transaction waits the read out;
  Enter or a double click into a frame's text goes on too, and waits for a publication on its way to
  the page. While the canvas has no current graph, handles from the last one stand inert; a press
  waits, shown busy, and takes the object of the same key when a current graph arrives (an `#N`
  object only in a graph of the same tree shape), taking the keyboard too unless the person moved it
  outside the page meanwhile, and with the way the pointer went meanwhile: a drag still held goes on
  from there, and one released is committed once, on that graph. Escape gives a waiting press up, and
  nothing moves. A Crop handle's press is taken by the same image's part and a drawing tool's by the
  same page, each also committing a crop or drawing dragged and released while it waited. A waiting
  press hears its pointer on the page and around it, so a release on a handle drawn anew before the
  press is taken is still its own; taken still down, it is followed the same way, whether or not its
  new handle holds the pointer (a browser may refuse or take back capture there): a move with the
  button down goes on with the gesture, its release commits it there, and a move with no button or
  another press commits it where the pointer last went. One the graph cannot take (gone, another tool, none within ten seconds) is
  said on the canvas line, never dropped silently (EDITOR_APP
  ["A press that meets pending work"](EDITOR_APP.md#a-press-that-meets-pending-work)). Images, rectangles and lines move through their own transactions (an image keeps
  resource, clip and fit; a line's handle moves its signed end, coincident ends refusing).
  The rulers over the view's edges (EDITOR_APP
  ["Rulers and the page edge"](EDITOR_APP.md#rulers-and-the-page-edge)) and the baseline grid's
  lines capture no input and never enter source, recovery or output; there is no magnetic
  alignment, custom guide or pointer threading.
- **Story capacity.** The status bar reports each story's overset in the adopted publication:
  text beyond its frames, never discarded bytes or an overfull line. Capacity comes from the
  immutable snapshot; a stale or failed composition is shown unavailable, never assumed to fit.
- **Page order.** Moving a page earlier or later captures a complete permutation, checked natively at
  the expected revision; exact record bytes move with their internal comments, intervening commas,
  whitespace and gap comments stay, and frame references and threads keep their objects. The
  identity order is a no-op; Undo restores the source.
- **Native graphics.** Drawn shapes are planned like frames: exact geometry, page, a line's stroke
  width and a fill's channels; a shape's kind is fixed and it is `#N`. The editor's wire carries a
  line's run (end minus start), which the graph keeps exact; endpoint addition precedes ties-even
  materialization, and a collapsed shape refuses, as does output collapsing one
  ([OUTPUT](OUTPUT.md#drawn-graphics)). Coordinates are page-local with no body-margin translation.
  Equal values are a no-op; a value with an interior comment refuses.

### Proportionate updates

A publication after an edit takes, by exact proof, what the edit left equal from the last one and
builds the rest; every stage keeps its cold result as the oracle. `LITRYN_PUBLICATION_REUSE` is `on`
by default, `off` matching nothing, or `verify`, which also computes every taken result cold
(serialization, captures, composition of any story whose pages were taken) and refuses any
difference; `LITRYN_NATIVE_PLAN_REUSE=off` has no plan store and shapes and composes cold;
`LITRYN_PARAGRAPH_EDITS=full` takes the full build for every edit. Each shortcut has a negative
control in which a wrong base or difference refuses under verify. A failed proof, refusal or
allocation discards what it built, and the full build runs from the same inputs, unobservably.
`litryn.editor_reuse_oracle`, `tests/editor_paragraph_edits.mjs`,
`tests/editor_page_foot_edits.mjs` and `tests/editor_publication_reuse.mjs` drive edits under verify against the control and cold routes.
In `litryn.publication_splice_allocation.*`, and in `litryn.publication_splice_allocation_calls.*` where
the edit runs a call, each allocation of a paragraph's edit in a paginate's story fails in turn:
nothing leaks, the next publication equals cold, and the next edit in that paragraph takes the
paragraph-local edit again.

- **Units.** Paint is per page, the packet a unit for each page, run of lines and line, each numbered
  relative to what it stands in, so an unchanged page encodes to the same bytes after an edit before
  it, whatever number it then has, and a moved line keeps its unit and paint records
  ([OUTPUT](OUTPUT.md#publication-packet-version-23)).
- **Authored update.** Changes among one body's children, at any depth, lower only those children
  into the body's persistent sequence, one splice for each run of children holding changes (a
  command of several, as Replace All, several carets or a style set over paragraphs makes, states
  each), path-copying the sequence and making each node round it again once; untouched children keep
  their pages, origins and locators. A child found equal to the one it stands for is not made again,
  so an Enter replaces one paragraph and makes two; one that only adds or only removes children is
  stated to the text's readers with the item beside it. A change to a story's name, arguments or
  delimiters lowers that declaration whole, one in a `\document` that `\document` alone.
  An edit that parts a body in two, joins two, or changes what holds one lowers what stands beside
  the change and hands the other children on, with every node in them
  ([FRONTEND](FRONTEND.md#incremental-lowering)).
  `litryn.authored_update` compares every result with full lowering, and lowering work is the same
  beside 1, 100 or 1000 paragraphs, in an item of a list in a list or a note beside 100 or 1000
  others at every level, and where such a list or the block round it is parted and joined again. The
  children a change spans are found by descending the sequence by width, not by walking it. A
  Content node whose body is a sequence lists no children: they are its sequence's items
  (`REUSE_BODY_CHILDREN`), so making it again maps only its own and its construct's targets. A node
  that holds at most `LITRYN_REUSE_ITEM_NODES` nodes keeps its children itself, whatever its kind;
  every reader asks a result for a node's children and is not told which form holds them, and the
  suites run again with every body a sequence (`litryn.authored_reuse_sequences`,
  `litryn.authored_update_sequences`, `litryn.random_edits_sequences_KIND`).
- **Realization by paragraph.** Itemization records live in per-paragraph reference-counted chunks
  relative to their paragraph (`litryn_text_chunk`), held by the story store and charged as building
  them would be. A chunk packs its records in 32-bit fields (an item in 20 bytes, a mapping in 44),
  or holds them wide when one of its numbers does not fit. Building it finds a mapping's supplier in
  a table, so the work grows with the paragraph's mappings, however many Texts it is set from. A
  paragraph whose Text locators, entry state and settings equal a held chunk's takes it where both
  authored results are of one initialization (`litryn_authored_reuse_related`); one with a
  generated mapping, marker or heading is never kept. A text
  realized whole looks among all the chunks of the last one, a walk among those that stood where it
  makes them again. A chunk ends where its paragraph ends, so it also holds the records left before
  the paragraph by empty ones since the chunk before (a gap's space before a story's first
  paragraph), and then no later itemization takes it. The evaluated view holds the same chunks.
- **Shaping** is one retained result per story, never changed once made: a later one holds what the
  two share, so either may go first and several may be made from one. Open shapes the story into one
  reference-counted chunk. On an edit the driver's changes name the replacements.
  Every paragraph in the certified gaps keeps its records by reference. In a
  replacement of equal length each slot has a single candidate at the same offset.
  For an unequal replacement, the evaluated view nominates moves by authored
  node and offset within the owner's paragraphs. Only a change of position
  within the replacement can split it, to keep the new records together.
  Candidates must be ordered, in range and match in full. An unchanged
  result holds the whole sequence of the last. A new
  paragraph can also replay runs from the corresponding slot in the replaced
  interval with equal text, keys and context. Neither operation searches for
  another alignment. Numbering changes can affect both marks and note bodies.
  The result states the runs of paragraphs it made again (`litryn_typesetting_report.changes`, as
  an edit map states its runs); line breaks and hyphenation add the kept paragraphs that have other
  records now to the runs, and the plan store takes the other paragraphs' plans by place.
  A shaping is a persistent sequence of rows (`typesetting_rows.h`): one a paragraph, or
  several for one of more than 1,024 clusters, cut about every 512
  [where its text stands apart](TYPESETTING.md#shaping-an-edited-paragraph-again). A row reads one
  chunk and says nothing of its place. The sums over the rows
  before it number its records, runs, bytes, paragraph and items. Any of them is found in
  time logarithmic in the rows, and next to the last one read in constant time.
  A row's records stand by field, each field a column (`record_columns.h`): one that is the same
  in every record of the row, or counts on evenly, takes no bytes, and any other takes one, two or
  four a record, whichever holds how far its values lie apart. A record is put together where it is
  read. That is about eight bytes a character, where the records as written take 116.
  A row owns its columns in one allocation. A composed run whose clusters and glyphs fit
  in a row and equal the records read there (checked at build time) reads them in place. Other
  runs keep their own. A composition holds the arrays and shaping rows its paragraphs read in
  a shared sequence (`hold_records`). It takes those references by the same paragraph ranges
  as the plans, so a kept paragraph can outlive the composition that made it without pinning the
  shaping of the entire text. A paragraph is equal when its signature (its chunk's bytes and records,
  its place, its contexts by value and its plan inputs) is. A signature holds the paragraph's text
  chunk, and copies its bytes and records only where the chunk can go before the shaping does: one
  that is not keepable and that another allocator than the shaping's made. One chunk at one place is
  equal, and two are compared where they lie. So a letter copies none of its paragraph's text, and
  reads none of a paragraph whose chunk the last itemization had. The shaping holds the identity of
  the typography store its signatures were made against (`litryn_typography_store_identity`). The
  input stamp names the itemization.
  The shared edit map checks the changes against both paragraph counts and keeps
  the transition with the result. Across two passes derived from one capture,
  `litryn_edit_between` combines their replacements in that capture's numbering.
  Only gaps retained by both passes survive. These retain all shaping inputs,
  including supplier values and objects. Byte and item displacements are constant
  within each gap. A layout gone on with reads the same text realized again and keeps its
  stamp, so the edit after a completion shapes its own paragraphs alone. Missing evidence,
  drop caps and styled first lines require validation of the whole input, using the same
  replacement rule. Across typography stores without a shared pool the address
  comparison expires, including for marks kept from an earlier pass.
  Against the same store a paragraph whose signature holds the chunk
  now at its place, at the same offsets in it, with the same contexts by number and the same plan
  inputs, is equal without being signed; one with a drop cap, a first-line style or objects is
  signed when compared. An equal paragraph found otherwise has its new signature, not the last one's,
  so the last realization's chunk goes with it. Without shared records a paragraph needing comparison
  is signed again, its contexts, objects and plan inputs by value; a values record is signed once a
  shaping, and every context pointing at it copies those bytes. Each signature is a
  reference-counted record of its own, in a persistent block sequence: a later shaping holds the
  ranges it kept and puts its own signatures between them, and a signature lets its text chunk go
  with its last shaping. First-item positions come from the rows' sums. While matching
  paragraphs, shaping groups adjacent matches moved by the same byte and item offsets
  and shares their rows as one range (`typesetting_rows.c`). Suppressed items in a gap can
  change an item offset alone: then the first row of the range is written anew.
  Newly shaped rows enter the same sequence. The row a paragraph begins with has its
  policy, level and first-line style. Flags folded over the rows say whether a paragraph has
  a drop cap or a styled first line and find the next run in a face layout tells of, so
  nothing of a deleted paragraph remains on a list. A row holds the block of the runs that
  start in it. A run may go on into the rows after it: it ends where the next one starts, so
  an edit behind a row leaves the row as it is. A run view pairs an immutable record with the
  current paragraph, byte, glyph and cluster positions. The runs of one bidi context are found
  from the run that opens it. If the typography strings change, the result stages the kept runs with
  fresh keys in a separate block. The old rows and their blocks remain valid until the
  entire join succeeds. Each row folds a bit for each face of its runs, so
  `text_layout_faces.c` asks for the space and margin metrics of each face in use once.
  A run's key names strings by offset, which the store's content determines: the shaping keeps its store's
  strings (`litryn_typography_store_strings`), in one list with the shapings of the stores that share
  them, each knowing how many are its own, and a kept run's key is read again from the new
  store only where that store's strings differ. Stores end when fonts change.
  A paragraph made again shares the rows of its unchanged text at both ends and shapes only what
  stands between, between stores that share their records
  ([TYPESETTING](TYPESETTING.md#shaping-an-edited-paragraph-again)). `kept_clusters` counts what it
  kept.
  To locate marks, frame layout reads the first logical byte per supplier in each
  ordered chunk, using the current supplier bindings. It reads mappings directly for
  chunks without ordered, representable starts. One mark can span suppliers. A flat
  mapping walk checks the identities, order and positions under verification.
  The footnote renumbering test checks fresh publication and bounds shaper calls at 7 for an
  added note and 3 for its removal, with and without protrusion. A row holds the line breaks
  and hyphenation candidates found in its text, and a paragraph's first row its setup, so they stay
  with the rows a shaping keeps ([Opportunities](TEXT_COMPOSITION.md#opportunities)). Each shaping
  records what its rows were filled under, so one left by a failed layout has them filled then.
- **Plans and composition.** Each stored paragraph has a stable identity, numbered in its store's own
  range. Paragraphs the shaping kept take their key and candidates from the stored entry, and when
  the key and placement equal the entry's the plan is restored without hashing. A composition takes
  by reference, as pieces of the compositions that built them, each paragraph with the same identity
  and lines as the store's last one, and in a paragraph searched again each line whose
  [origin](#line-origins) is one of the last plan's lines. It composes the rest, so a letter in a
  long paragraph composes the few lines it changed. A mismatch refuses rather than falls back.
  A local walk starts from a generation placed by its regions, with the wraps and shapes in them,
  under a flow placed so too: a lane, span, table cell or anchor of either makes the build whole. It
  compares each placed
  paragraph with its earlier plan. The composer takes
  adjacent paragraphs in one run wherever both sequences are contiguous, even across a
  placement boundary. It reads plan lines only for the intersection with the placed range.
  Verification checks that intersection and compares the entire result with fresh composition.
  A whole build finds each paragraph by its plan's identity.
  A source edit can also invalidate a forwarded range. A local splice requires the other
  ranges to keep their lengths and the text's changes to account for both texts' paragraphs.
  A key holds none of a generated number's digits that are read where the text is shown, and those
  the text holds, of a number that is a run of its own, by its shaped glyphs and the hang of its edge
  digits ([TEXT_COMPOSITION](TEXT_COMPOSITION.md#generated-numbers)). So a mark renumbered to as many
  digits of the same widths and hangs finds its paragraph's plan. Shown digits that changed are the
  display's to compare, and a plan found with other digits in its text than its own shows a new
  identity, so no page showing the old digits is taken.
  What a layout leaves, its plans, their composition, the shaping and the line records, is never
  changed once made: each layout leaves its own, beside what it set out from ([What each composition
  sets out from](#what-each-composition-sets-out-from)).
  Only a complete candidate advances the revision for the splices and the semantic reads.
  The plan store holds each paragraph's plan as a reference-counted record, and the paragraph-local
  edit's generation holds every other paragraph's plan of the last one, making only the edited
  paragraphs' (PARAGRAPH_OPTIMIZATION "Owned selected-plan reuse"). A plan also holds its
  paragraph's kept record by reference, the searches of its making in reference-counted chunks, so
  the record goes wherever the plan goes and a paragraph's next search resumes from it
  (PARAGRAPH_OPTIMIZATION "Resumed search"). A local edit stores the selected lines it sets.
  Elsewhere the result reads lines, placement and scores from held plans. Each paragraph
  supplies its current bases and the final note placement supplies note positions.
  Replay checks the edited paragraphs against the search and checks all lines under verify.
  The composition states what it did not take of the one it patched (`litryn_line_compose_patch`):
  runs of paragraphs and of their lines, as an edit map states its runs, and for each gap between
  two one set of offsets, by which every record in it moved. An edit in places far apart so leaves
  every reader the lines between them, and a paragraph searched again leaves them the lines it
  keeps. A line taken again, from before one already taken or under another origin is stated as
  made. The patches of builds that followed one another are put together gap by gap.
  Justification, font expansion, letter spacing and margin protrusion keep no list of lines. What
  each makes of the lines a build composed stands with those lines (`src/line_records.h`), goes
  wherever they are taken and moves as they do
  ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#owned-selected-plan-reuse)). So the lines
  composed are the lines justified, scaled, spaced and hung, and no other. Counts kept before each
  line give the number of word spaces adjusted, fragments scaled, aligned edges that hang and
  overfull lines in a retained range. The records of 256 lines or more made in one build are packed
  once made (`src/packed_records.h`): in every 64, a word that is the same in all of them stands
  once, and any other is a column as in a shaping row. The stages' readers put a record together
  where they read it.
- **Parts of a long text.** The text's selected lines are composed about 1,024 at a time, each part
  ending with a paragraph. A part holds its own clusters, runs and draws, so composing a long text
  needs room for one part beside what it keeps. Its list of clusters in visual order stands only
  where that order is another than the text's.
  A line's height follows from its runs, its fonts' metrics and its paragraph's strut, and nothing is
  kept of it: whoever reads a line measures it ([Line geometry](TEXT_COMPOSITION.md#line-geometry)),
  which a page's lines are when it is built, and no others. The
  [frame flow](#the-frame-flow) holds no line: its reader puts one together from its column's box,
  the composition's position in it, read directly from the plan, and its measured height. The position
  reader maps a note line to its area after the thread and adds the gap once.
  Glyph geometry checks each line's records, and that it stands in the column holding it, when it
  emits the line. With page reuse it checks
  the partitions by their ends. The line reader checks each range against the preceding line's end,
  carrying that end across consecutive reads and finding it again on a jump. A column's cluster count
  is the difference of its composition's visual offsets. Verify still checks every range from the
  start. A pending page asks about line reuse when built.
- **Stamps.** A stage taking from its previous output publishes a session-unique stamp, the stamp it
  took from and each kept region's base differences; a consumer skips a content check for a unit only
  when its own previous output was built from that stamp and the unit lies in one kept region. A
  refused render stamps nothing.
- **Pages.** The page sequence consists of [views of the runs](#run-records-and-page-views).
  Each exact row identifies a paper box, placed lines and the pieces of runs on that page.
  A change in the plan with known bounds can prove the placement of an exact page from the
  last display at the same index before placing a line. The ranges must stand in order and the
  counts, extents and paper must agree. Such a page supplies its lines in the new numbering.
  With uniform paper the lines are relative to the body during placement. The display applies
  the offset to paper coordinates once. Verification places those lines independently.
  When the composition patch also proves the same inputs, the page can pass its pieces by
  reference ([Display runs](#display-runs)). Otherwise the display assembles them from the runs.
  After placement the driver matches exact rows in order ([Page moves](#moved-pages-and-lines)).
  It checks the paper, counts, flags, line positions, frame boxes, run slices and their bases.
  A line keeps its name while it is kept, so two names decide whether it is the same line:
  equal paragraphs fill pages that look alike, and only one of those is where a line stood.
  Records are compared by value for a line without a name. A run gives ranges into the composition.
  For a page rebuilt, the row comparison checks each line's displayed bytes and mappings in
  those ranges once, including origins and affinities. Under verify it also compares every
  cluster, mapping and draw of such a match independently. A pending page offers no match.
  Changed intervals describe both edits within a page and shifts by whole pages
  (`litryn_text_display_view.page_changes`).
  Unchanged rows may keep their blocks of lines and pieces, each charged in full to the new
  capture. The allocator that owns a block must outlive every reference to it. A different
  records allocator gets its own storage. A match never grants editing authority.
- **Moved pages and lines** <a id="moved-pages-and-lines"></a> (`src/page_moves.h`). A page's
  inspection regions, editing cells and stop sources say besides where its lines stand what they read:
  their paragraphs' items, mappings, components, targets and source. Whether that is the last
  capture's is proved once, for all who take from it. The paragraph supplying a kept range
  must be the one on the matched row. Consecutive empty paragraphs share a logical offset and
  can look identical while their caret stops belong to different sources.
  A paragraph whose chunk the view took from the
  last view, with the row of targets of that chunk, says what it said, every number moved, each kind
  by one amount for a whole stretch of such chunks (`litryn_evaluated_kept`,
  `litryn_forward_rows_moved`). Each flow keeps its place in its stretch across pages.
  The display's change intervals give the supplying pages in order.
  No individual records need inspection inside a stretch.
  Else the line has to show the same bytes and start at the same kind of boundary. Each mapping of
  those bytes must match its position relative to the line, its extent, supplier and target
  (`litryn_items_moved`). A matched display page can supply the last capture's records if all lines
  of each [flow](#display-lines) move by one amount per kind and any forwarded inputs' gaps and
  repeated table rows move with them. Consecutive pages moved alike form one run. In a text with
  gaps their lines also follow one another in both captures. Where no paragraph on them was made
  again only a gap where the run's text meets another page's can differ, so the first and the last
  line of each flow in the run are asked for theirs; else each line of the page is.
  Inspection locates the first page’s segments and then walks the rest of the run in order.
  The third count in `pageReuse` gives the number of pages proved.
  The regions and cells pass by reference. Word, sentence and paragraph boundaries depend on the
  surrounding text, including pending pages. Two reused lines, one after the other in the text and
  moved by one amount, stood so in the last capture, and each tells the other what it did. At any
  other end of a reused line the text beside it may be another: beside a line made, past a deletion
  that leaves every surviving line unchanged, and where the next line is on a pending page. From
  there the lines are read again as far as a word, a sentence or the blanks round the paragraph's
  first and last word reach (`read_from`, src/native_edit_capture.c), and no others, however many
  lines the paragraph has. A match grants no editing authority.
- **What stands behind a column's lines** (`app/native_column_paint.c`). Each column of a
  [built](#pending-pages) page has one row, whatever stands in it: the boxes and gradient stops
  its paint names, the starts of its tables' parts, the parts of its paragraph boxes, the header
  and footer rows it shows again and the bands the inspection reads. The collector reads the
  column's lines once, in order; a table and a box each open and close there as their paragraphs
  begin and end, so that one round many pages is read a column at a time. A row numbers lines from
  its column's first, so it holds wherever the pages before it put that line.
  It also records what it read beside what every column does. A read is named by a line of a page,
  with its paragraph and those round it up to the text on either side, whether its table's row is
  an odd one, and whether the line after the read is placed: one read for each range of the
  column's lines, one for the rows it shows again. After the page moves are proved, the row driver
  takes the last capture's row where the column starts at the same line of the same page and every
  read stands: its page is in such a run and its paragraphs were kept. Nothing asks what kind of
  part the row holds. A row that read a line placed nowhere, or that shows rows again of a page not
  built, supplies none to the next capture. A complete row must agree with the independent build
  under verification. The page proof then checks the bands and the gaps before the inspection and
  editing cells can pass.
- **Lines.** On an unmatched page the display reads each line from its run record ([display
  runs](#display-runs)). Geometry supplies the previous composition line. The display checks the
  records there and passes contiguous ranges in display order (`origins`, `pageReuse`'s fourth
  count gives their total length). On a page that is not
  the last capture's moved, each line's cells and regions are taken, moved by one difference per
  kind, when the line is proved to read what a line of the last display read ([Moved pages and
  lines](#moved-pages-and-lines)), with equal cluster count and logical length, its block start,
  baseline and end moved by one amount (`pageReuse`'s sixth count): the line at its place on the
  page the display matched, or the one the display matched to it. The page after a paragraph being
  typed in reads that paragraph's end, and the first footnote the end of the text, and only that
  line is new. Taken regions and cells stand as ranges of the last capture's chunks, one range for
  consecutive lines moved alike, admitted by each range's extent and line boxes (moved with it, or a
  column holding its cells' height whose sides, where a gap is among them, moved with it) rather than
  record by record. After placing every segment,
  inspection checks which chunks it will hold for a page, four or more lines or at least one quarter
  of their regions. Shorter ranges share those same chunks wherever they occur in the new order.
  Otherwise they are repacked to release the unneeded storage. The membership check uses
  live chunk addresses only during staging. Every range still needs its own proof.
  The indexes count the records they still read (`checked_regions`, `checked_cells`). A gap passes
  with its line where that has the same ones at the same places; empty paragraphs and
  other cell kinds are built. The lines whose regions are built are listed once
  (`litryn_inspection_lines_built`), and glyph outlines are bounded for them alone. Each chunk of regions or
  cells keeps a table of its lines (where each starts, its extent and the kinds it holds), so a moved
  line is found, admitted and its range's extent joined line by line without reading its records,
  and the inspection packet measures a line held whole by a table the same way; the tables cost
  each chunk about one extent per line. Under verify the capture from nothing compares equal.
- **Display lines** <a id="display-lines"></a> live per page in immutable reference-counted line
  chunks (`litryn_text_display_line_chunk`): each line's numbers (input and composition line,
  paragraph, logical start, first cluster and glyph) relative to its flow's first there, its place
  on its paper, and its line box and column box with the page and reading order relative too. A
  page's lines are of two flows (`LITRYN_PAGE_FLOWS`): the text's own, and its footnotes, which are
  numbered after all of its own lines. An edit so moves the notes of a page before it, and not the
  text there; counted by flow both stand, and every record a page has (its display records,
  inspection regions, editing cells, paint and packet runs) counts so. The page
  directory holds each flow's bases; readers take a line, its box or its numbers through accessors, in order
  through `litryn_text_display_reader`. If placement is proved from the last display, a
  page keeps that display's chunk by reference, and its lines are not placed again. A page matched after placement can also keep
  the equal chunk. Verification builds the lines independently and checks equality. Each line chunk
  built takes a record id from the session's counter; a page taking another display's chunk (or,
  under verify, building one proved equal to it) keeps that id, so a reader holding results per page
  keys them on the id, which stays exact after the chunk is freed, where a chunk's address does not.
  A line chunk also holds its lines' paragraph range about its first line's, so a reader asking
  which pages reach a paragraph range reads pages, not lines
  (`litryn_text_display_page_paragraphs`). A page's pieces hold its placed lines and their run
  records. The paint can take the page in paint order. Verification checks the clusters, draws and
  styles of the exact lines on that page against their composition and paint inputs. The display
  holds its composition by reference where the plan store keeps that composition, and reads its
  mappings and text from it, a mapping's line read in paint order where that differs; a composition
  held elsewhere is copied. Each line is checked against its composition where the display builds
  it; a line it shares was checked when built.
- **Page records** are [pieces of runs](#display-runs). Staging holds the runs and placed
  lines before commitment. A failed build drops those holds. Readers see the numbers and
  positions of the current page through the directory of bases, including when a retained
  run has moved to another page. Indexes are assembled from page chunks checked by summary, page box, line
  boxes and seams. A page's line boxes are one record, a page box chunk (`src/page_line_boxes.h`,
  held by reference): the display makes it with the page's lines and shares it while they stand.
  An index holds its pages' lines as rows of runs over those chunks (`litryn_page_rows`), each run
  with its first line's reading order and its frame. Making the rows proves that each reading
  order is taken once and each box has an extent. A text's editing index holds its inspection's
  rows, and a publication's rows are its texts' runs in paint order over the texts' own chunks. No
  owner copies or compares its boxes with another's: verify's cold captures and cold packet check
  them. A reader that knows a line's page reads its box from that page's runs; a lookup that misses
  walks pages, which the publication counts (`litryn_page_rows_box`), so a reader searching per
  line shows as work growing with length. A chunk of regions, cells or boxes has a number of the
  session's own (`src/record_ids.h`), and its line table gives one to each line's records: what the
  packet had of them is told by those, holding no chunk
  ([OUTPUT](OUTPUT.md#publication-packet-version-23)).
  An index has one order beside the cells' own, which is the one they are painted in: by target,
  and in a target by place in the text (`src/native_edit_order.h`). A line's cells are put in it
  once, when their chunk is made, and only a chunk with a line painted in another, as one written
  from right to left or with a gap is, holds which stands where. A chunk names its runs, the
  stretches that follow one another in the order from line to line; the index's order is those runs
  merged by their first cells into pieces, or nothing where it is the cells' own. So a page's notes
  or a broken formula cost a few pieces where they stand, words given to a command, a gap and a line
  from right to left none, and no cell of a kept page is read for them
  (`checked_cells` in `src/stage_work.h` counts those read). A target's first cell and the cell at a
  place in the order are found by halving. A segment names a range of a chunk and where it stands, and
  nothing its chunk can say: the range's extent is read from the chunk's table of lines. Parts of a
  page with fewer than 1,024 cells each are put together into one chunk, and one that would keep a
  chunk of four times its cells is copied out of it, so a page has few segments however many edits
  it has seen, and an edit copies no more than those. On a page several texts share, each contributes
  the segments of its runs there; where another text's lines stand between two of them, a range of a
  segment each.
- **Page count changes** keep every story's last result as a source, take what a page paints and
  holds of the packet from the last publication's page of the same name, wherever that stood, and
  try the implied counts first ([Continuation](#continuation)).
- **Serialization.** What a page paints is a record, one row of a driver sequence a page
  (`app/native_pages.h`, `app/page_paint.h`). Its name is all it follows from
  (`litryn_native_scene_page_names`): the display's line chunks its lines are of by their ids, one
  chunk's for good, where its frames stand, what else it paints by value, the inks and the paper. A
  page takes the record of its name from the last publication's sequence, wherever it stood there.
  When a named page shifts, its hash locates the first candidate in the driver's
  unclaimed range. The driver checks the full name and continues past a collision.
  Paint and packet assembly each reserve one temporary slot per page in the driver's
  replacements and read those ranges in order. Inserting a page can put a matched
  neighbour in the replacement too. A replacement can still take a part from outside
  the ordered match by its full name in the last sequence. A [pending page](#pending-pages)
  keeps the paint last shown at its page number, if any. Verification stages every page
  and makes the parts of the current text independently, including those of pages
  that stayed. If a pending page still shows different paint, only the previous
  publication can supply it. The same function makes the missing parts on a first
  publication and after an edit.
  Inserting or removing a page need not repaint later pages. Only a page that defines
  a clip, a mask or a gradient names it by the page's number and is painted again
  when that changes. A page painted again takes the text of each line drawn before
  from the record that holds it, found by the line's name
  ([Display runs](#display-runs)). A record also holds what its section says of its frames, the
  glyphs it draws and the pictures it places: the outlines are written again only when the glyphs
  drawn on all the pages change, and a picture's file is defined once however many pages place it. A
  page's units of the packet are another record of the same machine (`app/page_packet.h`), named by
  the page's own unit and by the chunks its runs' boxes and records are in
  ([OUTPUT](OUTPUT.md#publication-packet-version-23)). While pages are pending the packet lacks
  their units, so a replacement also looks for its part in the last whole publication.
  A page made again refers to the units already held for its runs and lines and supplies
  any that were missing. A story's edit targets have a written unit
  (`litryn_section_unit`) per capture row and a directory segment
  (`litryn_section_segment`) per block of rows. The [capture](#semantic-lists-and-editing-targets-by-chunk)
  supplies both the blocks and the remade rows. The driver projects those ranges onto the blocks
  (`litryn_rows_project`). A whole kept block supplies its segment. A block crossing a cut takes
  each kept row's unit and writes only the remade rows.
  The pages' records are segments already, the outlines', the pictures', each page's section and
  its paint (`litryn_page_body.segments`), and each page's units of the packet
  (`litryn_page_packet.segments`). The writer puts a piece in place of each list, including each
  story's target segments. The header counts their entries without walking them. The other
  segments hold the bytes between lists and section ends. Each such segment equal to one of
  the last list is that very segment, held by reference. The list is made beside the last one and
  replaces it only with the publication, and a segment lives while a publication or the worker's
  sent list holds it. The sections are then their header and the segments alone
  (`litryn_native_publication_sections`): the writer's buffer and pieces go, the directory being
  made from the entries as it is written, and the live snapshot, the whole send, the transport and
  its `verify` copy read the segments. Under `verify` the sections the segments make must be the
  cold output exactly. Outside those lists the writer emits every directory entry and
  compares the resulting segments by value. Every pending page writes its section.

#### The paragraph-local edit

The change reported by the evaluated view names the replaced paragraphs and the corresponding ranges
in its predecessor. It can describe several changes, an insertion with no predecessor or a deletion
with no successor.

Composition is told one list of changes, in the numbering of the last layout, that each stage before
it adds to: the paragraphs shaped again or signed otherwise, and of those kept each that has other
line breaks, hyphenation candidates or setup than it had (`litryn_paragraphs_fill`). A paragraph that a
stage only looked at again is in no change, and so is one that was edited and came out the same.
It is placed again all the same, from the plan it had, when the view told of it: its words may be
others under the same glyphs, or painted otherwise, which the lines' own records and the pages
holding them follow. Without the view's word nothing is held.
Continuing a stopped layout preserves its input stamp. The optimizer checks the candidates,
defaults, regions, groups and note measurements. No classification of the paragraph as plain
text is required, so a change to an empty paragraph uses the same range as a text edit.
The composer walks its plan store's last generation (`src/paragraph_walk.c`): a sequence of the
paragraphs' plans, and one of where the first paragraph of each run in a region starts (its region,
the extent used, the footnote area and the carry owed; a footnote body starts at the notes' area's
top). What must be placed is known first, as the walk's *stops*: the paragraphs told of and those of
every change, those with a footnote that has other lines now, the first that may read a region that is other now,
and those an object the text goes around has set again, each to the whole of its keep group, those
that meet made one. Between two stops each keep group is one of three. It stands as it stood, with
every later one up to the next stop, when it starts where the last generation's paragraph there did
and owes as many note lines, each as high, and the regions it may read are as they were; but one
that was kept with the paragraph before it, a changed one, is placed, since it may have been split
for that one's sake alone. It moves with the groups around it inside its region, as far as a wrap
below them: one comparison of the two starts and the two regions settles the whole run, whose plans
are held unread. Else, at a region's end or top, at a break, beside a wrap, or where a note's lines
are owed, it is placed from its own plan. An edit in several places, a heading and its line in the
contents, so costs what each place costs, whatever stands between them.
Each lookup prefers the previous occurrence. A record may
supply several keys. Plans use one for inputs with placement and one for the inputs alone,
so a placement miss can still find breaks to replay. All keys use the
same splice and label maintenance as the node and read indexes, and is verified against a flat
reconstruction. The stage must compare all inputs before taking a candidate. The
generation is then the last one's two sequences with the replaced plans and, in each part the walk
placed or moved, the runs' starts spliced in; where every paragraph stands it is those sequences
themselves. Under verify both are compared with those of the same request built whole: the lines,
numbers and places each plan sets, independently of the regions its placement was made from, and
every run's start. Staging holds the fresh plans and which paragraphs are held; a rewind
returns discarded lines and key bytes to the quota and shortens the ranges. Where no later region absorbs the change, every
paragraph to the next stop is placed. The stages after it are told each stretch of
paragraphs it placed or moved, with their lines, as the last generation numbered them and as this
one does (`litryn_paragraph_optimizer_report.stretches`): what lies between two of them stands where
it stood. The regions may be other too, with the text or alone (a
moved object's wrap changes no text): some added or taken away at the end (a page more or fewer, as
the page counts a paragraph's lines move are tried), another measure or extent, a wrap's blocks in
them, a shape. The store compares its generation's with the flow's and names the first and the last
that are other (`src/paragraph_region_store.c`). The first paragraph that reaches one is a stop: a
generation bounds how many regions past its end placing a
keep group read, as a line tried in a region it did not fit did. Text before it stands by its cursor
alone, and text after it only past the last region that is other. The notes' bodies occupy the last
range, and their measured heights, first lines and joins are what the text above them is placed by.
With a trusted change, unchanged regions and the same composition request, gap, measure and grouping,
a simple flow takes the last measurement by reference. The walk places a body an edit changed as it
does any stop and compares its lines with that measurement; where one is other, every body is
measured again and every paragraph placed (`LITRYN_PARAGRAPH_SPLICE_PLACEMENT`). A different region
count changes the starting cursor. That pass measures again. Equal measurements allow the text walk
to use the same splice checks. The areas the notes stand in follow from the plans of the text's
paragraphs and from its runs (`litryn_optimizer_taken_by`), under verify compared with the cold ones.
Only the lines the build composed rather than restored are checked against their composition,
spacing, scaling and advances (all under verify). The [frame flow](#the-frame-flow) states every
line that is other than the last flow's or stands elsewhere. A page none of whose lines the
composition or the flow states so is eligible to take the last display's placement
at its index when the line count, extent, flags and box agree. Uniform paper also requires
the same initial line. Within each flow, all ranges must move by the same amount. Realignment
can require a new placement. A change in page count still allows a match. The row comparison
can find a displaced page once its new placement and pieces are known.
Source bindings still require their own checks. The driver supplies
realization and the evaluated view ([Realization by chunk](#realization-by-chunk)).
Semantic lists and editing targets use the view's changes
([Semantic lists and editing targets by chunk](#semantic-lists-and-editing-targets-by-chunk)). The
realization states the edit once in every numbering, as an edit map (`src/edit_map.h`: in each
space the range the edit replaced and its new length), and the view moves its kept records through
it: a number before the range stays, one past it moves, and one inside it refuses.

Layout's inputs per paragraph (its
spacing, strut, indents, keeps, breaks and table places) are a function of the story's settings,
the paragraph's own and its neighbours' (past the list markers and objects standing apart between
them, and through a table it is in) and the table space the paragraphs before it leave; when the
view took the last one's chunks (`litryn_evaluated_taken_from`) and the realization was driven from
it, so every byte the edit changed stands in the story's text and its settings are the last ones
(`litryn_document_driven_from`), the inputs of the paragraphs the view made again are made again,
with those of the paragraphs whose reads reach them and those after them while the space they are
handed differs, and every other paragraph's are the last capture's, moved past them (under verify
every paragraph's are made too and must be the same). The inputs carry an identity and, when made
from the last ones so, that identity and the runs of paragraphs made again: the layout the plan
store keeps was made from inputs it names, and when they are the ones these were made from, one
comparison, it compares struts and spacing only in those runs.

#### Node handles

An authored update never gives a live node another handle, so whatever is keyed by a handle across
revisions (driver chunks, graph sequences, forward targets, semantic lookups, retained publication
data) never meets a different node under it. A made node standing for a removed one takes its
handle: the document root, its content and every node round what was spliced, each made again above
it; each child made again in the shape it had, node for node; and of what lies between two such
children, each node whose bytes the edit left alone, whatever holds it now
(`litryn_reuse_changes_same`). So a paragraph split or joined gives the paragraphs other handles,
and the calls in them keep theirs, with all they hold; so does a call that is put in another one.
Every other removed node's handle is left a hole that names no node again, and every other made
node takes a handle past the last (`litryn_reuse_store_remap_nodes`). The node count is then a
high-water mark: an array by handle is sized by it, and a walk of every node goes through
`litryn_authored_result_next_node`, which passes the holes. Name handles stay dense, as nothing
keeps one across revisions.

Compaction renumbers every node in handle order and leaves no hole. The update states it as no
splice (`litryn_authored_reuse_measurement.renumbered`), so the next publication is made whole. An
edit compacts the store only when its holes pass half of the handles and number at least
`LITRYN_REUSE_COMPACT_FLOOR`: the half bounds the handles at twice the live nodes, and the floor
keeps small documents from ever paying a whole publication for churn, as a few splits and joins
in a short text would otherwise pass half. Typing meets it only after long churn of
paragraphs made and removed (at 264 pages, thousands of splits and joins), and there is no
compaction at idle (ROADMAP step 2). Measured at 264 pages of prose in view (`LITRYN_PROFILE_CUT`
deleting half of a 528-page text first): the join that compacts costs 610 M instructions and about
100 ms, a whole publication, where the same join taken costs about 240 M and 55 ms; a letter with
half the handles holes costs 107.1 M against 107.9 M after the same deletion compacted, so holes
at the bound cost nothing measurable. `test_authored_reuse` proves that edits move no live handle,
that made nodes take new ones, that a large deletion compacts, and that a failed compacting edit
leaves the last result whole; `test_authored_update` that no node an edit left alone is given a new
one, over each of its edits and 500 random ones.

#### What changed between two results

`litryn_authored_reuse_changes` (`src/authored_reuse_changes.c`) states what differs between two
authored results of one initialization, read from what they share: however many edits lie between
them, through undo too, and whichever is the older. A page, a sequence and a body are never
written again once a result is published, and no page's number is given twice, so an item or a
subtree of a sequence that both hold is the same in both and is passed whole. Only what is not
shared is looked into, inwards from the Content node asked for, so the reading costs what differs
and how deep it lies: 263 nodes, children and subtrees looked at for a letter three lists deep
beside 100 others at each level, 335 beside 1,000.

A node is the one it was where it has the handle it had and says what it said, though it stand
elsewhere and hold other children. Each import numbers the nodes it makes (`reuse_node.made`), and a
splice gives a made node the number of the one whose handle it takes where it says the same: of one
kind and state, its origins where the edit moved them, and each change that meets it inside one node
it holds (`litryn_reuse_changes_same`). So the nodes round an edit, made again above it, are no
difference, and a node that says something else is one with all of its bytes. A long paragraph that
an Enter or a join made is another node with children that another held: it differs where it begins,
and with those of its children that the one in its place has not.

It states the ranges of bytes that differ and the runs of the node's own children that hold them,
a call whole where what it is called with differs, and nothing (`stated` false) where a compaction
or a whole lowering lies between the two, or where the other files of a book are not the same in
both. The ranges are the edited file's: no byte of another file differs then. A body is no part of what a command of the language is
called with; that of an element holding text (a `\paginate`'s) is not known here from any other
value, so a reader names the text it asks about. `litryn_authored_reuse_share` holds a result for
a later reading, at a cost that does not depend on its length.

#### Realization by chunk

A story's realization (its itemization) and its evaluated view are made by one driver
(`src/chunk_driver.h`) from the story's last ones. Their output is a sequence of chunks. Each is a
paragraph, with the records before it that no paragraph holds, or one part of a long paragraph; the
last holds the records after the last paragraph.

**Levels.** Every node written in the text is a *level* while the walk is in it, whatever its
command: each stands in the one before it, the text's own first (`open_level`). Its typography
context tells what stands in it how it is set, and three things a walk asks: whether paragraphs and
blocks stand in its body, as in a `\block`'s, an item's or a list's, or the text of one paragraph,
as in a heading's, a link's or a mark's; whether what stands in it reads its node too, as items read
their list's options (`node_read`); and whether it says of itself what all it holds tells, as a row,
a figure, a caption and a collected note do (`sums_up`). What a call made, and what a name stands
for, is written elsewhere and is no level.

**Runs.** A full realization walks the text's events (`src/content_assembly.h`): a child entered,
the gap between two, a note's body where it is collected, an entry of a `\contents`. It cuts the
text wherever nothing but bodies is open and the paragraph before is complete: before a child or a
gap of the text's own body or of a `\block`'s, a quote's, a list's, an item's or a table's, at any
depth, before each note the text's end or an `\endnotes` collects, and before each entry of a
`\contents` but its first, which stands with what came before the contents. The chunks from one cut
to the next are a *run*, made together: mostly one paragraph; an item's first with the start of its
list; a row's, all its cells; the text's last with what closes round it. A table has its first cut
after the first row with cells, which tells its columns, and none between rows that a cell spans. A
table Lua made, a figure with its caption and an equation have no such cut inside: each is one run,
as long as itself. A note's body is written elsewhere than what it is collected after,
and an edit between the two moves only one, so they never share a run: blank text before the notes
that no paragraph holds is left out, and what was read there is the last paragraph's.

A long paragraph is cut too, past the first 8 of its children, which are its Texts, its marks,
formulas and calls and those in a mark or a `\format` of it, before about one in 32 (`part_before`),
and that is the one cut there is inside a heading, a row, a figure and a note. A `\verbatim` is such
a paragraph, whose children are its lines. There a space of the paragraph's own, or
of the mark or `\format` the child is in, stands beside a word or a formula, or a line of it was
ended before, so no word, grapheme, link or label lies in two parts, and the parts together hold the
records of the paragraph in one (`litryn_text_flow_part`). Another language can go on from one part
into the next: the part before hands it on, and both are one `Span` of the tagged structure
(app/native_semantics.c). A list's marker, the lines of a header or footer and text with
a right-to-left override are not cut, nor are the cells of a row that one spans out of or into, nor
a caption before the first row of its table. The child's handle tells whether it is one of those. It
keeps its handle while it stands ([Node handles](#node-handles)), and nothing written after a place
tells of a cut there, so a text walked whole is cut where a later walk of a part of it cuts it. Two
results that give the same nodes other handles are cut at other places and have equal paragraphs,
items and mappings.

A cut hands on, as the prefix value of the chunk before it (`resume_state`), all that what follows
reads of what came before: the kind of place and how deep it stands; whether a paragraph goes on
there, and on which side of the cut its space is; what the last paragraph left
(its separator, a pending break, its generated line ends); whether a paragraph beginning there goes
on from the block before it, and from text before that, and whether the paragraphs before unindent
it; whether the text has shown nothing yet; and how many gradients the typography's store holds. It
names no byte, occurrence or context, so it reads the same wherever the place stands. What a level's
command found when it was opened, where what stands in it needs that later and no context tells it,
is kept with its node (`litryn_content_found`): of a figure its object, which comes after a caption
written first, and how many columns it spans; of a `\contents` what it lists and the least level of
that. It is kept once, by the chunk before the first cut made after it, whichever levels that cut
leaves open, for an edit behind the cut may end one there. A walk that goes on takes it as it is,
and one may stop only where the levels open found the same. A table found its columns, its header
rows and its footer rows, which its own record in the typography's store holds; how far it has come
is its rows before the place, counted, and what the last context made in it tells: a row, whether
the caption stands before it; one outside the rows, what the table has held until there
(`litryn_typography_rows_told`). No count is kept with a level, for an edit before it in the same
level would change it.

**The edit** is what changed in the story's text since the evaluation it is made from, however many
edits, and of whatever texts, lie between: `litryn_authored_reuse_changes` reads it from the
authored results the two were made from. The *settings* of a story are what its evaluation reads
outside its text by no name: its declaration, and the values, files' sizes and Lua readings its
bytes name, the first part of its key (`litryn_story_key.settings`), with every value where it may
show a name and every file's size where a command ran for it ([Retained story
results](#selected-story-paint-production)). Where they are what they were, the text's Content alone
is asked about. Where they are not, as when a letter writes the first use of a value, the whole
document is, and the change is stated only when all of it lies in the text. None is stated for a
frame's text whose page has turned to the other side, which its alignment reads: that is made whole,
as is a text whose own options changed, and one with calls of Lua in its options that the edit did
not touch but that a [limit](SCRIPTING.md#limits-of-one-call) met before them now leaves without a
value, or no longer does. So a letter in one text costs the others only what they read of it, and
the next letter in another is made from that text's own last result. A text that stands in another file of a
book is in the same case as one that a letter elsewhere left alone: the ranges are the edited file's,
no byte of the text is among them, and its own last result stands but for what it reads.

It is stated in bytes. `litryn_story_change.touched` holds ranges of the source the last realization
was made from, in order and apart, with every byte of the text that changed and every node in it
that is replaced or made; every other node, those round a range among them, keeps its handle ([Node
handles](#node-handles)). An Enter makes two of a paragraph, and of each mark, format or list item
round it that the editor ends and begins again there, and a join makes one of two, with the children
they had: of such a node a range holds only where it begins, and others what differs of its children
(`litryn_authored_reuse_changes`). The first chunk of a run counts the bytes
of the text's own body in the run, those of a call, an `\include` or a reference its own once
whatever it shows, the footnotes and endnotes whose marks and whose bodies stand in it, and the
bytes of those bodies. So the run a byte or a note stands in is found by a prefix sum, and no chunk
states where it stands: the realization states the byte its text begins at
(`litryn_content_realization_text_start`), and what was written or deleted before it moves that
alone. Where nothing in the text changed, only the runs
that read a value that changed are made.

An edit states nothing of what the graph was made from besides the source: the project's files, and
whether Lua it declares stands in untrusted (`litryn_publishing_outside`). The size of a picture a
file holds or Lua draws, a value or an option Lua gives, and what a command's call shows turn on
these, so a story's last text is taken only where both graphs were made from the same: a file that
comes or changes, or trust given, realizes the text whole once.

**A walk** makes runs again (`litryn_content_realize_driven`). The driver asks for one at the run
each touched range begins in (the run before it, where the range begins with the run and no child
begins there now, as the place itself may be gone, or where the child after a cut inside a paragraph
no longer begins as the cut asks) and at each run that read a value that changed. A row, a cell, a
figure, a caption and a note say of themselves what all they hold tells. So where a range holds more
there than bytes of one part of a long paragraph, as after an Enter, the walk makes the run each of
them begins in too (`make_kept`). In a table with footer rows it asks for as many rows before that
too, for a row is a footer by how many follow it, which its own reading counts.
The walk opens again the bodies open at the run's start, which the last realization's occurrences
tell (`litryn_text_place_opener`), on a typography store derived from the last one
(`litryn_typography_store_derive`), and reads the text's events on from there. It stops at the
first cut, at least a chunk on, that stands where one of the last realization stood past what it
was asked for and hands on the same value, in bodies that give what stands in them the same: the
nodes that were open there, or others whose typography contexts give the same
(`litryn_typography_context_gives_same`), as the second of two that an Enter made. The items of a
list read what the list is called with themselves, and so do the parts of a table and a figure:
those must be the nodes they were (`node_read`). What stands between two walks is taken by reference.
The rule is one for every body at every depth: an Enter in an item of a list inside a list makes
that item and the new one; a `\block` put round paragraphs makes them and what follows them, as all
inside it stands deeper than it did.

Where a walk changed what a later run reads, it names that run to the driver
(`litryn_driver_build_name`, never an earlier one), which has it walked too:

- the bodies of notes whose marks came, went or moved among the others, of a body whose bytes were
  touched the runs those stand in, and what enters the bodies where there were none or are none now.
  The k-th body collected is the k-th mark's, so a walk that reaches the bodies asks for each by its
  number, its mark met by a walk or held by a taken chunk;
- the entries a `\contents` no longer lists or lists elsewhere, or the one others came before; and
  where none is listed any more past those, the last before them, which what follows the contents
  now follows.

An edit so costs the runs it touches and those that read what it changed: an item added to a
numbered list makes the run of a later item only where its number gets another count of digits or
its text holds [one of the digits itself](TEXT_COMPOSITION.md#generated-numbers) that comes, goes or
changes, as a list's marker and a note's label do in few fonts. One case costs more: a change
directly after a construct's closing brace is parsed with the construct
([FRONTEND](FRONTEND.md#incremental-parsing)), so all of it is made again.

**Problems.** A construct in the text that cannot be set stands in as its bytes
([LANGUAGE](LANGUAGE.md#problems-and-their-stand-ins)), and its run is a run like any other. A walk
that meets one has it answered as a full realization has (`litryn_content_drive_request.answer`),
the run holds the problem with its stand-in (`litryn_content_issue`), and a run taken keeps both: a
letter beside a problem makes its own run. A command's call is answered in the same way: a walk runs
the calls of the runs it makes, a run holds what its calls made, and the calls of the runs taken do
not run. A text is evaluated whole, each of its calls run, only where one of the document's totals
is limited (`litryn_document_totals_unlimited`): the call that crosses a total refuses the document,
and which that is only running them in order can say. The problems of a text are read from its runs,
in order (`litryn_document_issue`). What lacks a part, and a call to no command, are known where
they are met. A value or a part out of its place is known only as the text is set. The refusals of
what an edit makes are found together ([a text's evaluations](#a-texts-evaluations)), and the text
is made again with all of them standing in, their bytes among those touched. A walk that is refused
by something nothing can stand in for, or in a third round, gives way to a full realization. Whether
a name is a command's is the declarations' to say, and a change of theirs realizes every text whole.

Each chunk also declares:

- *Its node*, the one it is made from: the child, of the innermost body a walk may stop in, that it
  comes from, and in the run a paragraph begins in the paragraph's. Past a cut inside a paragraph
  each of its children has its own, and what stands open at the cut supplies there is that
  construct's; so a run alone tells what its chunks are made from, and a part that another paragraph
  takes over is made from what it was. An authored empty paragraph's where nothing supplied text;
  and for a note's body the note's, known apart from its mark's. A note's body is found by it.
- *What it reads by name*: a generated number its text shows (a note's mark, a numbered item's or
  heading's number), read from the semantic index by the element that has it, and what a `\ref`
  shows of its target (its label, number, title, or label and title), read from the target's entry
  by the target's element: the text the typography gives it (`litryn_typography_reference_shown`).
  An element written in the source is named by its node, one a call made by that call's node and its
  place in what the call made (`litryn_semantic_element`), never by its number in the story, so an
  edit elsewhere renames none. What is read of a label by its number is which digits the chunk's text
  holds itself ([TEXT_COMPOSITION](TEXT_COMPOSITION.md#generated-numbers)), then the label with those
  digits marked and a 0 for every other (`litryn_label_digits_mark`), so a number that changes in the
  others alone, and keeps how many it has, makes no chunk again. A
  `\contents` makes each entry a paragraph and a chunk of its own, which reads its heading's (or
  table's or figure's) entry by that element (its level, number and title), with page numbers the
  page the table of the settle pass sets for it, and, on the first entry's chunk, which entries of
  the kind it lists the index holds; each read names the contents' element as its reader. An entry
  whose title or page changed is walked again alone, as any other run is.
  What an id names is a read of its own, named by the id's key (`litryn_semantic_id_key`): the
  first entry that has the id, else the page, frame, story or paginate that has it, or nothing. So
  an id given to an earlier heading, given where nothing had it, or taken away changes what every
  reference to it reads, one that shows nothing yet among them. The page the settle pass's table
  sets for an id, the page count and the page of a `\page-number` in the text's own words are names
  too, and so are the document's title and its date (`\ref(\title)`, `\today`).
  A `\let` value shown as text is read from the graph by its place among the graph's values; no
  stated change can alter one, as the values a text's bytes name are among its settings, and the
  files and Lua they may come from are the last text's.
  A declared style whose values a run was made from is named by its place among the graph's, and one
  that something open where the run begins was made from by that node as well: a walk that goes on
  there reads it as the last one did. A run holding a call that stands as its bytes, refused as it
  was read, reads them all: any may have given what it was refused for. No value of it is kept. A
  figure's object stands for all the figure's bytes, its caption's too, so its run reads by the
  figure's node how far they go, and is made again where bytes there are touched. An object that
  shows an artwork or a drawing is as large as that, so its run reads the picture's size by its name,
  and so does the run a figure with its caption first begins in, which keeps the object for the text
  past a cut. The request names the styles that give text something else now and the pictures that
  have another size (`litryn_content_drive_request.renewed`), and every run made from one is made
  again; a text that stands in one style whole (its owner's `text-style:`) is realized whole.
  What Lua makes in a text reads by the same names. A running head reads what no name gives, and a
  note's mark or an `\endnotes` that a call makes, or shows from its body, pairs with bodies
  elsewhere by its place: a story with either declares nothing and is realized whole.
- *Which names it reads again*: those whose values may have changed. The session keeps the numbers
  of the last publication's semantic index ([The semantic index by chunk](#the-semantic-index-by-chunk)),
  and an index made from them states which elements' entries changed and which kinds' listings
  (`litryn_semantic_changes_state`). An index that is those numbers states no change; one made from
  neither them nor what they were made from states nothing. It states too which ids may name
  another entry (those of the entries made, removed, renamed or moved past another), and whether
  the graph's pages, frames, stories and paginates have other ids, when every id is read again. The
  walk then reads only those names, the listings when one changed, the title and the date, and every
  page a chunk shows, each found once in the settle pass's table (`litryn_driver_stage` `changed`):
  a letter in the text asks nothing more, one in a heading its own entry. What a chunk reads is told
  by the value it holds, so an Enter makes again the references whose targets it pushed onto later
  pages and no other. The index of what calls show states its changes as the graph's does. An
  evaluation made from an earlier one than the last publication's reads every name, as does one with
  no numbers kept.
- *Its page reads*, recorded for the settle passes (LANGUAGE §12) as a full realization records
  them, in its order and each by its reader's origin: a driven realization records them from its
  sequence's index, the chunks reading a page found by name, none walked, so a taken chunk's reads
  are recorded once a pass with no walk of the taken chunks. Under verify they are compared with
  those the full realization records.
- *Its counts*: on a run's first chunk what the run holds of the source and the notes (above).
  Paragraphs follow chunk order. How many bytes, items, mappings, occurrences and contexts come
  before a chunk is the text's own sum (below), which distinguishes consecutive empty paragraphs
  even when all have the same logical text offset.

A sequence's chunks are the entries of a persistent sequence (`src/blocks.h`) whose sums are their
counts, so a base is a prefix sum found in time logarithmic in the chunks. Each sequence has an
index from node and from read name to its chunks; a walk finds there the chunks a change names
and those reading each name, compares each name's value once, and takes every run of chunks
between those it makes by reference, the last sequence's subtrees shared, so its work follows the
chunks it makes and the numbers they read, not the story's length. A stage makes the chunks it is
asked for as any number of chunks, so a paragraph split, two joined, an item added or removed
replace k chunks with m, and on past them where it stops only at places of its own, as the
realization does. A sequence whose every made chunk is made from and reads
what the one it replaced did shares the last one's index when its record keys also agree.
Equal-length replacements preserve order labels. When a replacement changes length, the
driver keeps labels from both ends while all the keys at each position still agree.
This narrows only the index change. The stage must still prove any record it keeps.
Each index receives the difference of the old and new key sets at each label, so changing a placement key leaves the paragraph's node
and content keys alone. Repeated keys at one label count once. The driver's `index_ops`
counts distinct insertions and removals. Each chunk has an order label,
increasing with its place and folded in the sequence, so a key names its chunk by label wherever
the chunk moves, found in time logarithmic in the chunks; the index is a persistent B+ tree of
(key, label) whose nodes never change once made, a commit making new nodes only along its changed
keys' paths and sharing the rest with the sequences it was made from. The remaining positions get labels
between their neighbours'; when none is free, the smallest surrounding range of labels sparse
enough is labelled again (order maintenance, at most 248 chunks per chunk made, amortized; Enter
held at one place relabels on about one walk in ten), its chunks' entries and keys made anew.

Where a walk stops as the last realization stood, its typography's store holds as many gradients
before that place as the last one's did, and it takes those the rest names at the numbers they had
(`litryn_typography_gradients_take`). A gradient no colour before it names, added or removed, so
walks on to the text's end; and as a gradient is kept once and a later chunk may name it, a walk
that stops with as many gradients but other ones realizes the story whole.

**The text's chunks** are one persistent sequence (`src/text_sequence.c`, `litryn_text_sequence`)
that the itemization, the view, the display and every reader of a paragraph, an item, a mapping, a
supplier, an inline object or the text itself share. An entry is an immutable part: the chunk's
bytes and records, its suppliers (each one's owner, Text, context and the position its origins count
from), the paragraph that begins in it (`src/text_paragraph.h`: what it is, apart from where it
stands, its block held) and its inline objects with the names and notations they hold, every number
counted from the entry's base. A base is a source position, an occurrence and a context of the story
and how many blocks hold calls (below) before it, and with the bytes, items and mappings before the
chunk it is the sum of the entries before it, so an entry states how far the next one's base lies
past its own. The source sum is modular, as the bodies of the notes collected after the text turn
back. A chunk's source position is where its own text is written: the first place anything in it
has, and for one that shows only what is written nowhere (a page's number, a reference, an entry of
a contents, what a call makes) the byte where what shows that is written, never the end of the chunk
before it (`litryn_text_build_written`): an edit between two chunks moves each with its own text and
what is typed there. A chunk may go on with the paragraph of the one before it, so the sequence
counts those that begin one: a reader names a paragraph by its number and that count leads it to its
chunk (`litryn_text_place_of_paragraph`), a place says whose text it holds, and what a paragraph
holds is what its chunks hold together. An occurrence or context a part names is one of three: made
since the last cut, it counts from there; open round the part at that cut, as the list and the item
a paragraph stands in, it is named by its level, the innermost one that deep; the scope that
encloses the text is itself. So the part of a paragraph in a list reads the same however many items
stand before it. A number that is none of the three binds the part to its place, and it is taken
only where nothing before it moved. The occurrences made between two cuts are one immutable block
(`src/content_occurrences.c`) held by the entry before the second, those of the enclosing scope by
the sequence, so the occurrences of a kept run are kept with it, and what is open at a cut is found
from the last block at each level before it, in time logarithmic in the chunks. A plain one, an
authored node no call made, is its node, its parent and its context; what a call or generated
content adds is held for those that have it. The calls met between two cuts are held with their
occurrences (`src/content_calls.c`): each call's record and what it read, its placements, and the
declarations of what is edited through it, with the bytes they name, numbered from the first of its
kind in the block and placed from the entry's base, so an edit before them changes none. The
sequence indexes the blocks that hold any by how many of each kind they do, which finds a call by
its number in the index's depth. A call shown again past a cut counts there where it was met, and
binds the block that shows it to its place. Readers go through a cursor (`litryn_text_cursor`): the
same chunk or one a few away costs a constant, any other the index's depth. A reader that asks for
paragraphs in no order it can state lends its copy of the view a cursor of its own
(`litryn_text_itemization_view.near`). Flags folded over the sequence find the chunks holding inline
objects, an object's paragraph, a soft hyphen or malformed bytes without a walk of the others.
Beside its entries the sequence lists where the text's footnotes stand (`src/text_notes.c`): each
mark's paragraph and byte and the paragraph each body begins with, every place as how far it is past
the one before it, so a run is taken with its places and only the one where two runs meet is written
again. Which mark is the k-th, how many stand before a byte and which note's body holds a paragraph
are found in the list's depth. No array holds the whole text: a reader asks for a range of bytes
(`litryn_text_bytes_at`), which lie together where one paragraph holds them, and nothing that
shapes, breaks, hyphenates or composes reads past its own paragraph. A paragraph's record changes
only while the build that made it holds it alone.

A kept run is taken in one operation (`litryn_text_build_take`). It holds the run's blocks and
writes again one entry on each side of a change, where the distance to the next chunk differs. A
chunk whose positions lie on both sides of a change, as the paragraph whose note's body was edited
does, is added again over the same records with its suppliers moved. The run is refused, and the
story realized whole, where a position lies inside a change.

A stage's chunks may hold records (`litryn_driver_records`): what the stage made for a chunk,
reference counted and held by every sequence keeping the chunk. A record outlives the publication
that made it, so it is made in the session's store, never in one publication's allocator. A
replaced record is let go with the block of the persistent sequence that holds its entry, which a
later sequence may share, so at most a block's entries wait. With the session's record ids lent
(`litryn_driver_stage.ids`), a chunk made anew takes a new id as it is placed, and a taken chunk
keeps its record and id by reference. A stage with an exact equality and a shape
(`litryn_driver_stage.equal`, `shape`) has each chunk it made compared with the chunks the made
ones replaced, those the change named and those made again past them, found among them alone by
shape and never in the whole last sequence. A made chunk equal to one of them stands for it,
backdated:
it keeps that chunk's record and id, its own record is dropped and no id is drawn. Within a
shape, candidates stay in old sequence order. Once a match claims one, later searches jump
over the claimed run and extend the jump as they find more matches. A collision still needs
exact comparison. Rejected candidates stay available. The driver's `candidate_visits` counts
both jumps and equality probes separately from the shape search. The ids the new
sequence holds no more (`litryn_driver_report.gone`) are the change a later stage, whose chunks
are known by these ids, walks with. A failed walk may have drawn ids that no chunk holds. Under
`verify` every taken chunk is made again, one at a time, and compared with the one taken, its
record by the stage's equality; a difference refuses the walk. A walk counts its work in its
stage's count (`litryn_driver_report_count`): the chunks made anew, the reads checked and records
compared, and each run of taken chunks once, whatever its length. Paragraph inputs and
the pages of [repeated texts](#copies-of-repeated-texts) use the same row walk
(`src/driver_rows.h`), one function making the rows of a first build and of an edit. A row has
one chunk, a name local to the sequence, and a session record id when the caller provides an id
source. It counts one in the first space and what its stage says in the others. A name locates a
replacement. Only exact equality permits retaining the previous record and id.

The input walk resolves the paragraphs in each edit and their readers together, including
breaks moved onto markers and column-edge objects. A table hands its after-space to the
next row. The walk stops propagating at an equal prefix. Flags folded over the sequence
locate features without scanning all records. Page marks depend on breaks
after those moves. A flow with no qualifying break replaces its old marks with an empty
run. Otherwise the placed columns say which pages hold lines and the paragraphs with such
breaks, found by their flag, the first occurrence each opens. A side break marks its preceding page blank only if that page has no lines.
The same input rows flag block figures and paragraph boxes. The inline object inventory
also participates in deciding whether to visit the display for figures.

A paragraph's setup, what composition reads of it besides its text, with its placement fields and
its strut, is a result kept with its shaping
([TEXT_COMPOSITION](TEXT_COMPOSITION.md#line-breaking-and-hyphenation)). It is made of the
paragraph's inputs and shaping, of the setup of the paragraph before, as a marker hands its line
extents to the next, and of what the story's frames say to every paragraph: their narrowest
column, what a span measures and the baseline grid. While they say the same, only the paragraphs
an edit told of, those that follow another paragraph than they did and those after a setup that
came out another are made again. Else every one is, and those that come out the same keep the
result they had. The results' marks, folded over the shaping's rows, locate features and refusals.
A stand-in that changes the inputs is told like the frames' words. Setup so goes wherever the
shaping goes, that of a story's sizing and publication stores among them, and the geometry of each
store names the shaping it was laid out from.
A quarter-turned cell's setup has the unmeasured width for the probe, and the next layout asks
after that one. The measured setups stand beside the shaping, for this layout's composition and
geometry alone.

The view checks an empty paragraph against its occurrence, owner and origin as it does in a whole
build. Every chunk neither made nor added again is the last one's, its records held, its numbers at
the derived bases and its source origins moved through the edit map. Both full and incremental views
hold the realization's sealed text. Its bytes, paragraphs, boundaries, inline objects,
artwork names and maths notation stay alive with its sequence of chunks.
The realization charges their storage as it builds them. Each view charges the retained text
storage and the same logical records, bytes and visits as a full projection. The chunk allocator
outlives the holders. Only the realization owns the temporary construction data.
The view checks the chunks the realization made or added again and reads no other.
The edit map
gives each retained chunk's previous index and how its occurrence and context
bases moved. The view reads occurrences and calls from the text's sequence and copies none; it
checks those of each run the map states, and the contexts made, as a full build checks
them all, and charges as it does. The edit map states each run of walks apart, a paragraph's and a
footnote body's (`litryn_edit_map_runs`, as many as the edit made). It states what it took
(`litryn_evaluated_taken_from`: the chunks made, each run of paragraphs made in place of others with
how far the occurrences past it moved, and whether anything past them was numbered anew), and the
stages after it take each run alone: the semantic lists read again the runs' paragraphs and those
the driver finds handed another value, the layout inputs the runs' and the paragraphs reading them
(each holding the break, `first`, kept before-space and keep layout places, a break moved onto a
list marker or an object at a column's edge as it is made, so no layout copies or moves them), and
the editing targets the rows of the runs' chunks, every other row taken from the last capture; none
reads the paragraphs between the first run and the last.

Layout input rows also summarize each paragraph's own composition, hyphenation settings,
drop cap, styled first line and placement. The driver's bitwise OR over the rows lets layout
decide which features are needed with the current story defaults. An unindexed layout
folds the paragraphs directly. Verify repeats that fold and checks the summary before use.

**The typography's contexts** lie in runs (`src/typography_contexts.c`), each what was made
between two cuts, immutable and counted, and a store holds them by reference in a persistent
sequence: an edit makes the runs between its own cuts. A context's parent, paragraph scope and
first-line twin count from the context itself, its maker's occurrence and its note's from its run's
first; what was open at the run's cut is named by its level, the innermost context that deep; and
what encloses the whole text is the first run, named by its own numbers. So a context reads the same
wherever its run stands. A context states its own level: its occurrence's, one more for each of what
an occurrence makes one by one (a `\contents`' entries). A number that is none of these binds its
run to its place, as a part's does (above). Numbers are typed (`litryn_typography_number`) and read through
`litryn_typography_parent`, `litryn_typography_scope`, `litryn_typography_twin` and
`litryn_typography_owner_of`; a reader in order holds a cursor (`litryn_typography_cursor`), which
reaches a run a few away without the index, and a copy of the view lent one reads by it
(`litryn_text_context_at`). A context's properties, values and paragraph block, and the box that
block names, are records found by value and shared by every store derived from the first, so
paragraphs of equal boxes, as every note's, hold one, and naming one numbers nothing.
A table's records (`litryn_typography_tables`) lie in the runs that made them, the table and its
widths where it was opened, a row and its cells in the row's own, every number in them and in their
contexts counted from their first there. A row past the table's first cut names its table as the one
open round it (`LITRYN_TYPOGRAPHY_TABLE_ROUND`), which its contexts' parents lead to. So a table read
through a context (`litryn_typography_table_of`) is the same wherever its runs stand, and one
address among a store's is one table, row or cell; which row of its table one is, its alternate fill
asks, is a prefix sum (`litryn_typography_row_number`). The gradients its contexts name are one list
through the text.
The runs fold the decorations, colour or overprint, stroke, nested scripts, footnote marks and
tables of their contexts, so layout skips absent features; a mark still requires its current mapping and
body. Verify scans every context and compares the summary before layout.

No capture keeps its paragraphs' placements (the
composer's floor, keep and break before each, and the authored bytes it holds): an explanation makes
them when asked, from the layout's records the capture holds and its view's mappings. A table's cells are paragraphs, so chunks, of their own;
its tables, rows, cells and widths lie with its contexts, and the gradients its text colours and
lines name beside them, in the typography's store, which a realization the driver made shares with
the last one. An inline object's or maths' record lies in its chunk, with its notation and artwork
name: a walk takes each with its chunk, moved. A picture on lines of its own is its paragraph,
which lies in its chunk too; a block artwork's use, whose paragraph names the artwork, does not yet.
A story with a record beside its chunks (an artwork's block use) declares no chunks and is realized
whole. A picture's size reads its file, and the change the
session states holds the Source's edits alone, so files changed since the last publication leave it
unstated and the next realization is whole. The new sequence is staged beside the last one and
committed whole; a failure leaves the last one as it was. Under `LITRYN_PUBLICATION_REUSE=verify`
the realization and the view are also made in full and compared, chunk sequences included
(`litryn_driver_sequence_equal`).

#### Semantic lists and editing targets by chunk

A story's semantic lists (its tags, links, spans, formulas, language bytes and notes, the tagged
output's structure) are a driver sequence over the realization's chunks: each holds the records of
the paragraph that begins in it. Each chunk holds its records itself, numbered relative to it: a tag
of its own by its distance from the chunk's first tag, and one made before it by what it is, a
structure open where the chunk starts by its place among those open, the figure read there, or the
Note of the footnote whose body begins in it, by its mark's node; byte offsets from the chunk's
first byte; logical places from its paragraph's start, a tag's key so only when it is a place;
strings in the record. A paragraph writes the language its tags read into its own bytes, never
pointing into an earlier chunk's. Each chunk hands on a prefix value: the structures open at its end
(a list, an item, a quote, a heading, a note's body) by their nodes, whether an item's body has
begun, the figure a caption names and the language read as its bytes. It names no tag, no byte and
no note, so a chunk in a list of any length hands on the same value however many of them earlier
paragraphs added or removed: a footnote added to one paragraph reads that paragraph and the
footnote's own again, and those whose text holds a digit itself that the new count of their marks
changes. The walk seals each paragraph's records into its chunk as it leaves it, so the presentation
holds no list of the story's whole. When the view took the edit, one for one or as a range that
numbers what follows anew (paragraphs added, split, joined or removed), the lists' walk makes again
the chunks the view made, the range as many chunks as the view made for it, and each later one while
what it is handed differs, each read in a window of its own. It takes every other chunk by
reference, records and all: nothing is copied or moved, as nothing in a record names another chunk's
place. No link or span goes on from one paragraph into the next, so a chunk follows from its
paragraph and what it is handed; none is made alone where a footnote's mark made no Note of its own,
as many Notes as the realization counts marks. A capture's edit reads only the counts the chunks
carry (how many links and formulas the story holds); output reads the lists whole
(`litryn_native_semantics_lists`), each record numbered as the story numbers it and each body's Note
found by its mark, the next one first, with each display line's tag and the figures' boxes read from
the display then, and a link's place from the chunks that hold links. Under verify the lists are
also collected cold and compared chunk for chunk, records and prefix values included, and the
chunks' lists read whole are compared with the lists of a walk that never seals its window, so the
relative numbering has an oracle.

Each label's first placed line, each margin note's label and the first placed lines of headings,
tables and figures come from what each paragraph places (`litryn_native_places`): its labels, its
margin figures and the constructs it starts, kept by paragraph. A capture whose semantic lists took
the last one's chunks keeps the items of every paragraph outside the runs the walk made again, at
the paragraph's number now, and reads those runs, and past a run's end only while a construct goes
on there whose first paragraph the edit may have removed. The lists are then put together in
paragraph order, each label, heading, table and figure once. Its line is its paragraph's first in
the composition, placed where the display's ranges put it, so no page's lines are read; under
verify every display line is read and each paragraph's first line compared.

The editing targets are a row for each of the same chunks (`src/forward_rows.h`, by
`src/driver_rows.h`): the targets its mappings hold and each mapping's target, among them the gaps
of forwarded inputs that hold nothing, then the one its paragraph is itself, a blank line's or an
empty body's. A target's number is so its place in reading order. A row says
nothing of where it stands: its logical and source positions, its forwarded inputs and its notes
count from its chunk's, and what comes before it is the sum of the rows before it. The capture holds
no list of the inputs: their number is the rows' sum, input i the i-th of them, and the words that
are no input's are the text's own. Readers read the
targets through `litryn_forward_target_at` and the functions after it, each from where it read last
(`litryn_forward_cursor`).

A gap stands where its words would be seen (`src/forward_gaps.c`): where what is shown before it and
after it in what it stands in meet, or at the one of the two there is, or else where that itself
would be. No call is open where the text is [cut](#realization-by-chunk), so the chunks of a run
alone tell where the gaps of its inputs stand, and each is in the row of the chunk that tells it. A
run is made whole or taken whole: a row taken over holds the gaps it would be made with.

One function makes a row, for a first capture and after an edit: it asks the authored planner of
each Text, note body, blank line and empty body once, and an authority's Content is checked against
the current snapshot once per run of its targets. A capture takes the last one's row by reference
for each chunk its view took from the last one's, and makes the others. It takes none where the
last one was of another authored lineage, view or kind, or where its rows were made with another
allocator than this one's: the publication's records allocator, which outlives every capture that
may take them. Under verify every row taken is made again and compared field by field. Editing
always asks the planner again, of the current publication. How far a row two captures hold moved is
told by its bases alone (`litryn_forward_rows_moved`).

Inspection targets read records and logical positions. They follow the evaluated view's
changes even when lines move. Without that transition the targets are rebuilt. The snapshot's
`paragraphEdits` reports a fresh view, an unavailable or empty range map,
a changed dependency or the resulting placement of driven paragraphs. It distinguishes
a change of line count or position from a change of page count alone. The display checks
placement while installing line chunks, stopping at the first difference. This is diagnostic.
The snapshot also records the composer’s outcome (`litryn_paragraph_splice`), the stages that took it
(`litryn_paragraph_stage`) and the paragraphs whose semantic lists were read again. What a
taken row says of a Text is no authority: a text edit re-runs the scoped query when planned, and
verify queries every Text.

Text that layout fails at stands in ([LANGUAGE](LANGUAGE.md#problems-and-their-stand-ins), 3443).
Layout names the paragraph it was at (`litryn_text_layout_report.failed`), the presentation where
that is written (`litryn_native_report.unset`), and `litryn_publication_compile` composes the
document again with more standing in (`app/publication_unset.c`), until it is set or nothing is left.
Each composition after the first takes nothing from an earlier one and leaves nothing to the next
edit's (`litryn_publication_compile_report.unset`), and every compile starts with nothing standing in,
so what stands in is a function of the source alone. From the ninth failure on each takes in twice as
many paragraphs as the one before. A document that sets its text runs none of this. Under verify, a
kept record found wrong refuses the document as before.

The compile builds one graph (`litryn_publication_compile_request.counted`). When the last ready
composition continued a flow, grew a frame or placed text written in text, stood no object with a
wrap and drew no picture by a call, the session selects faces on the graph at the occurrences the
speculation tries first (`litryn_publication_compile_expected`), since declared faces do not depend
on occurrence counts, and the compile composes with it as the speculation's first attempt. What the
route reads of the minimum graph (what the texts' calls make, whether a flow continues, the uses of
artworks holding text, the pages written in paginate text) the counted graph gives as well. A
compile that composes again ([below](#page-passes)) does so with the graph of the composition before
it, where that was kept at those occurrences beside no wrap. When calls draw pictures, which a
graph of their own reads, or no composition of the speculation is kept, the minimum graph is built.
`paragraphEdits` counts the route (graph); under verify the minimum graph is built as well and must
declare the same faces, read the same and give the same for every call. The graph owns each frame's exact column width
and rounded edges (`src/publishing_columns.c`). A flow builds one set per used side.
Each body frame takes its side's set even across page insertions and blank ranges.
Queries bind the current page and side. A refused edge leaves the exact width
and other edges available when valid. Written frames and artwork frames supply
their own geometry after placement.

A story's column measures follow those sets in first-use order. Each set
contributes the number of frames it represents. The story records the
total regions, narrowest placed column, minimum column count, first frame
with a written baseline, balance and exact width and gutter comparisons.
A single-column thread needs no span agreement. An unplaced story has no
regions, so a table takes the virtual measure. A refused measure stays local
to the story. Text setup and table sizing read the same result. Spans take
the minimum over the same sets, including the rightmost columns for
right-to-left text. Placement, wrap and page identity still follow every
physical frame.

#### The graph's builds

A document with problems is published as if what each one leaves out were not written
([LANGUAGE](LANGUAGE.md) "Problems and their stand-ins"), so its graph is that of a build which met
none. A build finds many problems at once (`src/publishing_left_out.c`). It reads the parts of the
document each on its own: `\document`, any other root statement, a child of a page tree, a picture,
a use of an artwork. Where a part is refused its problem is noted, what the problem leaves out is
marked, the graph's tables and the collector go back to where they stood before the part
(`litryn_publish_mark`, `litryn_publish_go_back`), and the part is read again without it. A check of
rows made before, as of the names in them, notes the problem and looks at the next row.

A row made before can still hold what a later problem leaves out. Every stage of a build (the
statements at the root, the shared values, the declarations, each kind of reference) therefore ends
it where the stage noted anything, and the next build reads the document without all of that. The count of full builds in
`litryn_publishing_report.builds` is zero when an edit keeps the declarations
([below](#the-graphs-text-chunks)). A fresh graph needs one build when no problem is
found. Recovery usually needs two or three, according to how many stages find problems.
Problems are listed in the order found, a stage's together,
those of one kind as they are written. A problem that shows only without what another leaves out
comes behind those of the other's stage.

Pictures in text that are spelled alike are one picture, and what is wrong with it is told at the
first of them. Where that is no picture any more without what was wrong with it, as a group without
the one option that composed it, the same is wrong with each of the others: the next build reads
them each on its own. A picture that Lua in text makes is read from its spelling, once for all the
calls that made it, where the first of them is written. What is wrong with it is told at every one
of them, and all of them are left out.

What nothing stands in for refuses the document at its first such problem.

#### A text's evaluations

Some problems of a text show only as it is set: an option its command does not take, a value of the
wrong kind in the text or in a style it uses, a heading that is not one paragraph, a table's row
with more cells than the others. Realization refuses the text at the first of them. The call in the
text that this lies in then stands in as its bytes, or the option of a style is left out
(`src/document_evaluate.c`), and the rest of the text is only read on: each call, paragraph, row and
cell by its typography, nothing of it set (`look` in `src/content_realize.c`). Whatever else refuses
the text is so met and told in the same way, a table's rows while the table is read and a heading at
its end. The options of `\document` and of the text's own style are read, and left out, before the
text is.

Then the text is evaluated again. How often that is done follows how one problem shows behind
another, never how many there are: once without any of this kind, mostly twice with some, and once
more where one shows only as another stands in (a heading's second paragraph, once a call before it
does), or where a call's bytes cannot stand where it is written and the call round it stands in
instead (`litryn_document_report.evaluations`). The problems of the text are those its last
evaluation holds. What nothing stands in for refuses the text at the first such problem.

#### The graph's text chunks

The publishing graph reads each text item by item: the pages written in a paginate's text, a
story's reading for its semantic index (headings, figures, notes, lists, references, empty inline
formats), and the walks of every node (shared values read, figure and element sites, spot inks,
style names used, a node in error). Each root child's text (its Content argument) is a driver
sequence of its items (`litryn_publishing_text_chunks`), each chunk known by its item's node and
holding what the nodes in it say to those walks (`src/publishing_said.c`).

**A body with many children is read by them**, wherever it stands and whatever it is the body of: a
block, a quotation, a list, an item, a table, a row, a cell, a note, a format or a figure's picture.
Many are as many as the authored tree holds as a sequence (`litryn_authored_reuse_sequence`). The
item such a body stands in is read in stretches (`litryn_semantic_stretch`): what stands before the
first such body, each child of that one, what stands from its end to the next one, and so on inside
a child that holds one. Each is one chunk. The first is known by the item's node and one that begins
behind a body by that body's, so an edit in a long table makes its own row again and two stretches
for each body it is in. A text that is one answer is read whole: that of a heading, a caption, a
`\title` or an `\author`, an equation, and what is given to a command of the document's own, which
alone says what of it shows. A stretch that ends at a body says how the children stand there
(`litryn_semantic_standing`): how deep, in which list, item, note and figure, and whether anything
reads them. An edit in the body leaves its other children's chunks as they are while that is the
same, and otherwise makes them all again.

The walks of every node read symbols, records, Lua, nodes with problems, and the sites of breaks,
pictures, anchored objects and calls whose names require resolution. They read another call only for
a symbol among its arguments, which may name a value or a style, or for an option of its paragraphs
or their box. What such a node says is read once, with the item it stands in, into the chunk's
record: its name as it is spelled, the names its options give and what of a style each asks for, its
own paragraph properties where nothing declared has a say in them, and whether it is in error, a spot
ink or a picture. That hangs on nothing the graph declares, so a graph read again asks the tree
nothing of the texts' nodes: each walk looks up the names it was told, and reads a node itself only
where what it says hangs on a value, or a name may be a library's own. What a walk found nothing in
before an edit and finds nothing in after it leaves the graph as it is
(`litryn_publish_nodes_stand`): a symbol that names no value and no style, a call read for such
symbols alone, and one that names no artwork and no command that draws. So
`\format(font-size: 12pt)` or `\color(red)` put in, taken out or given another value changes
nothing, unless the document declares a `red`, and nor does a call of a command that draws nothing.
What the options of a chunk's nodes [ask the host for](#what-the-host-is-asked-for) is in its record
too, beside what it gives the semantic index.
A call's Content body is no argument to those readers. It
is visited independently, so a style used inside it still counts. Semantic reading and
page placement have separate inputs. A chunk counts, each a space of the driver,
those nodes, one where a reading reads it (it holds an invocation that can affect the semantic
index, an empty inline format, or something nested as deep as a reading goes; or it is one of an
item's stretches, any of which holds one) and its `\page` and `\spread` calls. The driver folds a
flag for each nonzero count, one for maths, for Lua and for code among the chunk's nodes, one for
an option that asks the host for something, and one for the call of a command that stands outside a text's own words, as a page, a frame or a
declaration does: what a text declares is found by it (`litryn_publishing_text_origins`).
Each walk seeks the next flagged item in logarithmic time.
An item counting nothing adds
nothing to it and leaves it as it was. Plain prose and calls that only affect layout,
such as paragraph markers and page numbers, contribute no semantic reads. Nested content
still contributes its own effects. The full semantic walk visits every item. The walks of every node
read, in the order they are written whatever edits made them, the nodes outside the texts' items (a
walk of the rest of the tree) and the nodes the chunks list. So rows numbered in that order, as the
uses of artworks in text are, get the numbers a first build gives them.
The warning reader (`src/publishing_warnings.c`) checks
quoted style names only in the main file's Lua body origins, including command
declarations, without executing the source. The chunks and the list are made once for all the builds of
a graph, since they do not hang on what is left out: a reader passes over a node that is.
A refusal uses the same list to locate nested setup.

The graph holds a share of the authored tree with a record of what it read (`src/authored_reads.c`).
A node can answer a question about its own spelling, flags, entries or children. A reader that
copies source bytes records the interval. A question asks only what its answer hangs on: whether a
body has text does not require its child count, an option is looked for among a call's arguments and
never in its body, and what a problem leaves out hangs on the nodes that hold it, not on how many
stand beside them nor on which paragraph they are in: put in another call or a format, it is looked
for again. Whether a text is blank, and whether one call is all it holds, are noted with their
answers and asked again after an edit there, so it does not matter which paragraphs gave the answer.
The comparison that describes an authored update also checks those answers. Where children were
replaced it goes by the nodes both sides have, wherever they stand now: each is compared, but for
those that one long paragraph took over from another as they were; what lies between two of them has
changed; and a node that was asked and is gone ends the reading. It follows each text's children and
records how origins surrounding an edit moved. Without a common numbering, or between books of other
files, it states no changes. The files of a book are one authored result, so its graph follows an
edit in one of them as it does in a document of one file.

The graph and the realization each follow the changes since their own last reading.
The graph can keep items between separate edits in any of its texts. The comparison states what
changed of the children of each Content node both readings have inside an edited item, so the graph
follows an edit into the body of one that is read by its children. Each driver gets the places of
the replaced chunks and, for a pure insertion, of the chunk beside it. When
an answer changes the collector makes the graph again, of the
[declarations](#the-graphs-declarations) that stand and of those it reads. It takes those
chunks either way, for what a text holds hangs on no declaration, and so what only evaluation
can read of it stands too. The semantic index compares its entries against the preceding
numbers wherever there is an exact account of the change.

**A graph stands until an answer its declarations asked for changes**
(`src/publishing_carry.c`). A caller of `litryn_publishing_build_values` lends the preceding
graph, or offers it once all borrowed rows have gone. Of one revision there is one graph: asked
for again, as when the publication in view is followed by the one that completes the other pages,
it gets one holder more and nothing is read. After an edit an offered graph that nobody else holds
moves in place, a text's view counting as a holder. All its answers must stand, and changed items
must say the same to the walks of every node, in order, and count the same written pages. Problems, missing
files and what was left out are rows like all others and move with them, so what is wrong in a
document costs its text nothing.

In both cases all else the graph was made from must agree: the file bank and its generation,
occurrence counts and placements, marks, growth, anchor wraps and the answers to Lua-valued
calls. Both the graph and the table of supplied answers identify each other. Adding an answer
ends the match. A request for stand-ins without any supplied answers can use another empty
table. A miss must be reported again. A module or a supplied picture table requires a full
reading.

The graph's table list (`src/publishing_tables.c`) gives each row type's source
locations, including those nested inside a record, or declares that it has none.
The build checks field and row types. A move checks every present location before
taking the graph. A boundary where two readings of one origin would give different
positions forces a full reading. Positions supplied by the composer stand only at an
exact layout match. An origin of another file stays with that file. After the caller's
pointer is cleared the build moves locations, exchanges the text chunks and constructs
the current index. The same reader in either case closes the graph and states warnings.
A failure drops anything taken and leaves the caller's output unchanged.

An edit can leave the preceding graph with the session for this comparison. Queries
and edits still require current source revision, files and trust. The numbers used by
the next document evaluation come from the last successful publication, even while a
new graph is being built. Publication failure drops the offered graph. Full paragraph
evaluation and publication reuse off supply no preceding graph. Under verify every
chunk is rebuilt and checked against a complete node walk. A graph moved or shared is also
compared with a fresh build for table lengths, source locations, names, problems, what was
left out, what the host is asked for and the semantic index, and so is one that took declarations.

### The graph's declarations

Each `\page`, `\paginate`, `\story`, `\artwork` and `\spread` is a chunk of the same driver
(`src/publishing_rows.c`), known by its node. Its record is how many rows its reading added to each of
the graph's tables. The rows themselves are there and nowhere else. The next graph copies them from
the tables of the last one:

- `src/publishing_tables.c` lists for each row type where it names another row. A number among the
  declaration's own rows goes with their first, and one from before the declarations is asked for. A
  declaration that adds to a table whose rows have no such list, or that names a picture's file, a
  dash list, a gradient's or a tab's stops or a spot ink, is read for every graph. So is one that a
  Lua-valued call answers.
- The same place lists which members later stages fill, and what each is as the row is read: zero,
  none or an empty name. A copy has that again. A new member that a later stage fills goes on that
  list, and the oracle below refuses a graph where it doesn't.
- A source location moves with the edits since the last graph.
- Later stages put the pages and the stories in an order of their own. Where each was read is kept
  beside them (`page_places`, `story_places`).
- What numbers the unnamed (frames, drawings, paginates, pages, spreads) goes from one chunk to the
  next, so a declaration is read again when the ones before it count otherwise.

What a declaration reads beside its own statement it asks for by name: a shared value, whether one
has that name or not; the styles, as one; the settings of `\document`; and where the rows of a table
begin. A name's answer is another once its statement is edited or a name it asked for itself
answers otherwise. A number or a colour is compared by what it is, so `\let(b: a * 2)` stands
while `a` does; any other value is another once any `\let` is. After an edit the driver reads the
declarations that the edit met, those whose rows can't be copied, those one of whose answers is
another, and with a new one the one before it. All others have their rows copied.

A `\command`, `\use`, `\font`, `\include` or `\lua` that is edited, new or gone, something left
out, a module, a document with Lua, or another file bank has every declaration read. The names a
graph holds are shared with the one it took rows from. They are held anew once they take twice what
they took when every declaration was read last. A graph that stands over an edit
notes which statements the edit met, and the next graph reads those.

What its declarations asked is noted for a graph made this way as for any: the questions of the
last reading and those asked now. The bytes read then are noted where they stand now, without those
the edit put among them, for whoever read across it was read again. A node asked again has its new
answer alone.

Under verify each declaration that was taken is read as well, and the rows of the two are compared.
Once the graph is finished, every row in it that can be copied is, as the next graph would, and
compared with the row that was read: a member that a later stage fills and its table doesn't list is
refused there. Both compare byte for byte, which takes a compiler that clears the padding of copies
rightly (`ROWS_SETTLE`: GCC from 15, Clang from 23); built by another they say nothing.

Each flow owns a range of written pages in source order. The graph records their
physical page indices in that same order for sizing and content assembly.
Sizing reads the story's flow directly. Decoration instances have no flow. It
walks composition lines backwards once, assigning each line the remaining
insertions whose anchors follow its start. The page anchors are ordered even
when line origins are not. An insertion before all lines follows occurrence one.
A collected endnote stands at its collection site. Page
expansion consumes each range once. When a spread waits for a left page, it and
the remaining pages wait together. Earlier pages stay in place. A blank at the end
of the text counts in physical order only. After placement the graph resolves
sides, page labels and body frames in `src/publishing_page_layout.c`.

Page order and generated frames use the same ranges (`src/publishing_pages.c`).
An insertion or a change of break kind starts a range. When both coincide they
make one boundary. Each boundary stores the last occurrence before it, the
cumulative count of inserted pages and spread blanks, and the next break kind.
The first range starts at the flow's first page. The graph consumes the ordered
break marks once, including runs of identical marks. It ignores marks beyond
the current sizing pass. Pages after the last occurrence affect only later flows.

Each range gives the first physical page, the occurrence offset, the count
and whether the pages are ordinary, opened by a break or blank. Random access
searches the boundaries. Body layout reads ranges in order, resolves width
once per side and suppresses column rules throughout a blank range. The graph
supplies its count of generated frames directly to the editor.

The graph stores physical ranges in order. A written page and a spread blank
each have one slot. An uninterrupted sequence of generated pages uses one
definition per physical side. Definitions carry their range start and period.
The first definition holds the initial layer bindings and a reference to
the numbering rows. A lookup by page index searches range starts
in `src/publishing_page_order.c`. Use `litryn_publishing_page_definition_at` for
paper, side and declared properties. Use `litryn_publishing_page_at` for the
current occurrence, number, label, id and layer bindings. A derived id's
numeric suffix identifies a candidate only. Compare the whole current id
before using its position.

The graph also describes the geometry that repeats within each range
(`litryn_publishing_geometry_at`). Paper dimensions, margins, bleed and slug
belong to one graph-owned paper record per used physical side of each flow
(`src/publishing_paper.c`). The actual page position selects the side across
insertions and breaks. A written page and a spread blank each have their own
record. The graph reserves all paper storage before placing the first page.
Each record holds the exact dimensions and the rounded trim, bleed and media
edges in layout units. Display and scene assembly read the same trim.
A failure to represent the trim is reported when materializing the page.
A failure to represent bleed or slug affects only consumers of the print extent.
Origins, ids, numbering and layer bindings belong to the individual pages.
A flow owns one body frame definition for each physical side it uses.
The graph orders written frames first, then the body ranges, then the copies
of repeated text. Read a frame with `litryn_publishing_frame_at` in
`src/publishing_frames.c`. Its definition supplies geometry. Its position
supplies ids, page, occurrence, next frame, column rule and paint binding.
For a body the graph finds the flow by frame index, resolves the occurrence
through the page boundaries and selects the definition by the resulting side.
Inserted pages can change that side while the body thread stays contiguous.
The last body ends the thread. A blank suppresses the column rule.
Each set of columns
also stores the outer frame bounds for text paint. Exact far edges round
by the same rule as rectangles. A shaped frame uses the outline at the
placed origin. Its inset and individual columns do not shrink this span. Numbering and the retained
story keys consume the same boundaries. The keys record counts and periods
and compare the exact values of each distinct position in the period
(`app/native_publication_geometry.c`). A written page or frame stands alone.
A decoration can distinguish the first occurrence and the two sides.
A wrap anchored in text splits the body range at its page without changing
the paper range. The graph resolves a link into a generated frame by offset
and indexes anchors by page and composition order (`src/publishing_anchors.c`).
Both body ranges and column wrap queries use that index. Frame setup
(`src/text_frame_columns.c`) gives the optimizer the logical column count
and one cycle of samples per body range. Written frames follow their thread
order. Range changes preserve page starts and sides, balanced columns
and first baselines. Wraps and shaped rooms still refer to the actual column.
The graph still builds the range index and the anchor index on each pass.

While resolving object wraps, the graph records whether any blocks or
outlines can reach text. Placed anchors add blocks. The thread column
summary records whether any frame is shaped. Composition
(`src/text_frame_rooms.c`) and the
publication keys use these facts to omit absent geometry. Presence still
requires exact column queries. The current summary of wraps spans the
graph, so an unrelated wrap can still cause column queries.

Numbering uses the same driver (`src/publishing_page_text.c`). Each physical
range reads its count, first occurrence, numbering restart, counter style,
generated id stem and label prefix. A written page and a spread blank each
take one range and keep their current id. Slots identify those inputs only.
The previous number passes between ranges. A restart can bring it back into
agreement, so the following ranges retain their records even after a shift.
Each record owns the label strings and generated ids. The graph binds the
same id to an occurrence and its body frame. No source location, edit target
or page position comes from a numbering record.

The driver checks every range's inputs at present. If an insertion changes
the number of ranges, later slots can change too. Under verify it compares
taken records with fresh spelling and checks the sequence against a full
build. A physical range borrows the corresponding interval of the record's
rows. It reads a page's label and id by offset without copying them to a
page array.

A page reads its own paint order with
`litryn_publishing_layer_at`. Each row is local to the page. A body row binds
to that occurrence's frame and a text item to the page's instance range. Within
one graph the next occurrence takes the same rows when its owner, decoration
selectors and ordered item inputs agree (`src/publishing_layers.c`). This works
across inserted pages. Verification flattens the tree again and checks each
field and the row count. The editor still receives the fully resolved order.
With placements the first occurrence and each page with instances have
separate bindings. Extra runs of bindings are indexed by their first page.
They share the same page definitions and numbering as the first run. Within
a run the break class and owner are fixed, and the physical side determines
the selector. The graph binds one cycle and counts all its uses.

Artwork text placement and layer binding take the same selector intervals
from page order. A kept text place ends an interval even when there are no
other instances on that page. After the first cycle produces no text, the
rest of that interval has no instances. When text repeats, that cycle's rows
stand for its copies on every page of the interval. Each row
(`litryn_publishing_instance`) places a frame and refers to its written story.
Copies are numbered page by page after the single stories and the other frames, and an interval's run
(`litryn_publishing_copy_run`) says which row and which page a number is
(`litryn_publishing_copy_at`). A page added among pages alike thus makes no
row. A copy's id is its page's with the text's own after it, spelled where it
is asked for (`litryn_publishing_story_id`). Off-page warnings check one
cycle of each layer run. Its top-level objects and output box repeat by
side. A source location receives the warning once. Verification walks
every position for placement, layer flattening and these warnings. Wrap
geometry uses the same page selector as paint, including after a break
and on blank pages.

A generated page and its body frame refer to the current flow for the source
location of its argument list (the insertion point for an omitted list).
They have no source range of their own. A declared
page or frame carries its own origin. A spread blank keeps the spread's origin
and an item frame keeps the item's. A diagnostic can report these locations.
An edit still needs proof of its authored owner in the current publication.

The graph still builds the physical ranges on each update. It checks every
numbering range and rebuilds the column geometry for each used side. Semantic
reading still visits every item holding notes, headings or lists. Only the graph
used for face selection retains chunks between publications.

#### What the host is asked for

Which fonts a publication needs hangs on the whole document: the families its `font-family` and
`math-font` values name and where, which lists it writes, and whether it sets maths, holds Lua or
has code (a `\verb` or `\verbatim` with a body, or Lua whose text has `verb`). So do the hyphenation
packs a host may fetch before it composes: the languages its `language` values name. The graph
answers both (`src/publishing_asked.c`). The value of an option that names a font or a language, a
string, a list of strings or a word, is read where the chunk of a text is made, into its record, and
once for the nodes outside the texts' items. The graph's lists are made from those in the order they
are written: each value once however often it is written, and each family of a `font-family` with the
node that spells it. What the nodes hold is a flag of each text chunk, and noted for the nodes
outside the texts' items.

So the answers follow the texts while the graph stands. A letter beside them reads none of them
again, however many there are. A font or a language written, changed or taken out in a text makes
the lists again from the chunks' records, and maths or code only changes a chunk's flag. One
outside the texts, as a style's, reads the graph afresh, as any option its declarations read does.
What
is left out for a problem still asks. A library's file has its own answers in its own graph: the
session, `litryn compile` and the language server read the document's and those of each library it
uses (`litryn_library_next_asking`), and tell the families there are not of the document's own files
(`litryn_font_catalogue_unknown`). A document whose graph is refused is not composed and asks for
nothing.

The browser asks for the languages before a composition, while several packs can still be fetched at
once. The session then makes the graph that composition begins with and holds it
(`litryn_live_languages`), and the composition finds it there, so the question makes none of its own.

#### The semantic index by chunk

A graph's semantic index (`src/semantic_index.h`) is a driver sequence of numbered pieces
(`src/semantic_numbers.h`). Reading and numbering are apart:

- *What an item gives*: its facts (`litryn_semantic_facts`), the entries, references, empty inline
  formats and problems of one item of a text, read from its nodes alone, each place counted from
  the item's start. They are one piece of memory with the names in it. The item's text chunk holds
  them, so an edit reads the items it replaced. An item with a body that is read by its children
  ([The graph's text chunks](#the-graphs-text-chunks)) gives facts for each stretch of it, and each
  child its own. A stretch that ends at a list's body gives what the items have of the list: whether
  they are numbered, the first one's value, its `numbering:` and its `style:`. An entry standing in
  one that another stretch holds names it (`owner`).
- *What a name is* (`litryn_semantic_name`). A construct of no command of the language is a call only
  where its name is one of a declared command that makes text, and only evaluation can read what
  that gives. An artwork's name is a drawing, and any other's is shown: a shared value, or the bytes
  of a call to nothing or, until the document's Lua is trusted, to a command. Nothing written in
  those two is an entry. The facts hold every such construct with the records written in it, and a
  piece leaves out those of the calls that make no text. The numbers hold the names they were read
  by, and stand for the next index only where those are the same.
- *What a piece adds*: what each entry is counted as. A piece reads its facts, the styles' numbering
  and what is open round it, nothing else. An entry holds its number as the piece can say it:
  itself after a `start:` or a heading in the piece that begins the count again, else how far it is
  past what stands before the piece. What is counted together is a `what` (each heading level, each
  figure kind, the tables, the equations, the footnotes, the endnotes, or a list's items), and a
  piece holds for each how many it counts and what it has come to after them (`tally`). What is
  handed on is only what is open: one record for each body read by its children round the place
  (`enclosure`) with whose list its items are. The piece that ends at the body makes it and the one
  behind the body goes on with the one round it. Where it says what the last index's piece of that
  name handed on it is that one, so what follows stands. A caption has no number: its text reads
  its figure's or table's (`litryn_semantic_owner`). A piece is made again when its facts were
  replaced or what is open round it changed; every other piece is shared by reference, so a letter,
  an item, a note or a heading more makes its own piece and none behind it.

*A label is told where it is asked for* (`litryn_semantic_label`, `src/semantic_labels.c`); no entry
holds one. A piece is found by a key for each `what` it counts and one for each bit of how many more
than one, so how many a run of pieces counts is told from the keys' places alone
(`litryn_driver_sequence_keyed`), from the last piece that begins the count again on: in time
logarithmic in the pieces. `{1}` to `{6}` and a heading's default label read the counts of the
levels, each as the last heading there writes it, and `{p}` is told as the label of the item round
it. A reader that asks for one after another keeps where the last stood (`litryn_semantic_near`) and
goes on from there.

A story's pieces stand in the order it is read: its items', each `\endnotes` followed by the bodies
of the endnotes before it, then its footnotes' bodies, then its end. A piece's flags fold which
kinds it has, so a reader of one kind (`litryn_semantic_from`) passes over the rest. An entry is
found by its node, by its name in what a call made and by its label through the sequence's key
index, and its place among the entries is a prefix sum: each in time logarithmic in the pieces. A
reader that orders entries compares places; an entry's address orders nothing.

Each [repeated story](#copies-of-repeated-texts) follows the stories in reading order and
has independent counters, for its counts begin at its first piece. Even adding a heading at
the end of the body cannot renumber a header, footer or artwork frame. Their headings occur
in neither the outline nor running heads. A body with no chunks
of its own keeps its pieces when the authored splices leave it alone. A page inside a paginate
may itself be edited, so the index checks both its body's identity and the changed ranges.

*An entry's name* is the node it is written as, or of one a call made, where the call generated it.
Whatever is kept from one edit to the next names an entry by that: the reads of a text's chunks,
what tells whether two indexes read the same and the page table's rows
(`litryn_semantic_page_entry`). Its place is no name, as entries come and go before it, and nor is
what it says: an entry written anew in the same words is another.

The index of what a document with calls shows ([Generated
semantics](SCRIPTING.md#generated-semantics)) is another sequence of the same pieces. An edit
replaces in it the parts whose facts in the graph's index are others than when it was last made
(`litryn_semantic_numbers_differ`), so it too is numbered on from the last and a call in an item is
run again for that item alone, once for all the stretches it is read in.

The problems of the whole (a label given twice, a reference to nothing, an endnote with no
`\endnotes` after it) are found again only when a piece with a label, a reference or a problem was
made or taken away, or when the names of the graph's elements changed; else the last are kept.

An index made from the last one's numbers states what changed (`litryn_semantic_changes_state`): the
elements whose entries differ in anything a reader reads of them but where they are written, or that
only one of the two has, and the kinds a listing of which changed. An entry's label is one of those
things, and a piece that stands says nothing of it. So past each range of pieces made again the
counts of that range are compared with what they were there, and the pieces up to where a moved
count begins again are passed for the entries whose labels are told from it: they are stated, and no
piece is made for it. Numbers made from each other share a line and count, so a statement is refused
between two that are not one step apart. An index with a call only evaluation can read states
nothing; the one of what calls show has none.

Numbers also say, without reading an entry, whether they read as others of their line do: of each
story, and of the whole with its titles and authors, they hold the first count of their line since
which every one read the same, the entries' names among it (`litryn_semantic_numbers_read_same`).

A graph is given the last numbers with the edit's splices (`litryn_publishing_derivation`). A graph
at other page counts, in the same composition or a later settle pass, takes the text's items and the
index whole from the one before it, which the compile passes on
(`litryn_publication_compile_request.passed`). The evaluated index
([Generated semantics](SCRIPTING.md#generated-semantics)) is built of the same pieces: an item that
only evaluation can read gives the facts of a walk of it, every other the graph's own. Under verify
the pieces are also made from nothing and compared, and every entry is found by its place, node and
label.

#### The settle loop's bound

A compile composes at most `LITRYN_SEMANTIC_PAGE_PASSES` (four) times. Each pass with page reads
builds the table of where every target was set once (a pass over the placed labels, entries and
fields, then one sort by label), so each read is found in it in time logarithmic in its rows: the
references compared with it, the stories whose reads still hold retained, and the pages a driven
realization reads. A driven story reads every page it shows and makes again those that moved (*Which
names it reads again*), so a pass costs it a lookup for each and the runs of those; the table's own
build still follows the targets (ROADMAP step 6).

#### Run records and page views

A run holds at most 64 consecutive lines of one paragraph (`LITRYN_RUN_LINES`).
Glyph geometry builds a single reference-counted `litryn_run_record` for its clusters,
draws, turns, styles and rules (`src/run_record.h`). The display and paint read the same records.
A page holds its placed lines, their boxes and the ordered pieces of runs. A record can serve both
pages when a run crosses a page boundary.

The session lends each publication one counter (`src/record_ids.h`). A number comes from
that counter once. Zero means unnamed, as in a cold computation without a counter.
The counter refuses after `UINT64_MAX`. A record is taken again only where the run's
current paint agrees on the font resource namespace, colours, strokes and decorations.
The record clips their spans to the run's bytes, including the previous byte when the run
continues a paragraph. A dash pattern is compared by its lengths as well as its handle.
A turn fixes a point to the paper. A gradient names a resource in one publication. A run with
either is marked `single`. It receives no line names and no later layout takes it.

Positions count from the line's inline origin and baseline. Cluster and draw numbers are
local. Each line records how the numbers of its composition line stand relative to the run's
bases, including the source cluster, glyph, mapping, text and logical offsets. All the spacing
terms remain distinct. The common representation shares face and scale tables and keeps
extra placement and spacing only where needed. A value too wide for a packed field keeps its
whole cluster or draw beside the packed records. The placement and bases supplied by the
reader recover the exact records, including the advances and mathematical glue.

Packing checks that the lines account for every cluster and draw. Once the glyph use list is
complete, its temporary index space holds one word per cluster or draw. This records the
representation and side indices so the final write needs no second search of the face,
scale or spacing tables. The finished record owns its copies.

A new run makes its strikes, underlines, overlines and maths bars as it finishes its lines.
Each rule starts in the coordinates of its line. Each piece and page give the first rule
they show. Readers apply the line's placement and a repeated line's displacement on access.
A page that keeps its records also keeps its rule count, without reading its lines again.

#### Line origins

Each composed line has an origin (`litryn_line_origin`, `src/record_ids.h`): the composition of a
paragraph that made it, named by a number from the session's counter, its place among that
composition's lines and how many lines it made. A paragraph composed again keeps the origin of each
line its resumed search takes from its last selection, before the edit and past the point where the
search converges, the same line moved
([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#kept-lines)). Each stretch of its other lines
takes one new origin, as if a composition had made it alone. A composition's lines are cut into runs: n lines into ceil(n/64) runs as near equal as can
be, so none holds fewer than min(n, 32) lines. The composition takes a number from the counter for
each of its runs, consecutive, so a run is named by its composition's first number plus its place
among the runs. Lines are kept only in whole runs: where a stretch of kept lines begins or ends
inside a run of its composition, that run's kept lines are made again with the new ones, each known
as the line it was (its kept origin). A letter in a long paragraph therefore makes again the lines
it changed and at most one old run on either side of them, at most about 128 lines however long the
paragraph, and so does an Enter within it or the join of two (`kept_line_origins` in
`tests/test_paragraph_optimizer.c`); through a thousand random edits every paragraph's lines stay in
at most ceil(lines/32) whole runs (`origin_churn`).

A line whose text holds other digits of a generated number than its previous plan's did takes a new
origin, though it breaks as that line did; digits read where the text is shown
([TEXT_COMPOSITION](TEXT_COMPOSITION.md#generated-numbers)) are not in the text. A paragraph's key
holds the number's glyph advances and not its digits, and a plan taken with other digits keeps the
search of its first text. So neither an equal key nor a line found again in that search tells which
digits the plan's lines had; those of the two texts are compared (`same_numbers`).

A paragraph's plan holds its lines' origins as segments, one per stretch of consecutive lines of one
run, each a first line's origin and a count: a line's origin is its segment's plus its place in it.
A plan holds its segments by reference, and so does every later plan that keeps the paragraph,
restored, moved, replayed or spliced: no keystroke copies them. Origins belong to a plan, not to the
key its body is found by, so identical paragraphs keep their own. A build gives each line of a
previous plan to one of its paragraphs at most, with its origin (`litryn_plan_claim`). Paragraphs
claim in staging order, and of each plan only lines past those claimed before: the two parts of a
paragraph that was split keep its first lines and its last, and a paragraph joined of two keeps
lines of both. A rewind returns just the discarded paragraphs' claims, including those from a trial
of the note bodies. The remaining claims end before commit or failure cleanup. In a local walk the
old chunk belongs to the paragraph the walk matches to it. A match elsewhere by content alone
supplies a plan, with fresh line numbers and no kept line reference to the other occurrence. In a
whole build the paragraph that shaping kept takes its segments, or the first to find them if none
was kept. Other equal paragraphs then get new numbers with references to the equal lines. A
partner's plan gets new numbers too. So no two lines of a composition share an origin.

The composition's lines carry their origins (`litryn_line_compose_line.origin`), the continuation
line that ends a paragraph after a forced break included. A paragraph taken from an earlier
composition keeps that composition's lines: it is taken only from a paragraph of its plan's identity
whose first line has its first line's origin, so their origins are its plan's (compared under
verify). Balancing columns, top and bottom anchors and footnote areas move lines and never break
them again, so a line keeps its origin wherever they place it.

A run's record stands with the run's first line in the composition: with the build that composed
that line, which every later composition that has the line shares (`litryn_line_compose_run_record`).
Glyph geometry asks there for each run with a line on a page it builds, and no other. It takes the
record when it carries the run's number, which no other lines have, is painted alike
(`litryn_run_record_holds`) and has its drop cap where it stood; it makes any other and leaves it
there in place of the old one. So a record is kept as long as its lines are, on pages out of view
too, and nothing has to find what an edit changed. A letter in a paragraph of one run makes that run
alone, an Enter near the start of a long document makes no run past its paragraph, and a letter near
the start of a paragraph of 900 lines makes one run, as in one of 300 lines
(`long_paragraph_takes_its_runs`).

A turned line, a gradient's colour, and a run whose lines are not all placed or not all there make
records for one layout, which are not left with the lines; lines of no run are taken up to 64 of one
paragraph and one column at a time. Under verify every record taken is made again and must be equal,
and the pages kept by placement are given records of their own, for the oracle alone.

Open: a paragraph's first letter after Open is searched from the paragraph's start (the Open's
build keeps no search), and a tolerance pass the last build did not select keeps nothing, so their
lines take new origins and every run of that paragraph is made again. A search within a changed paragraph still writes retained lines
into its new body individually.

#### Display runs

A line's name (`litryn_run_record.names`) identifies its records relative to that line. The display
gives the lines of a new record their names. By the change of the composition's lines since the
previous display (`litryn_line_compose_patch_from`: the composition's own patch, that of its origin,
or the combined one through compositions between; all lines where none is known) the row driver pairs
them with that display's lines, in order within each replacement. A line whose complete records
equal those of the line it is paired with takes its name, every other a new one. The name stays
exact after the earlier display is freed. The writer uses it to find the text of a line it painted.

On a rebuilt page the display pairs every line so and keeps which line of the previous display it
is, where that one is exact and has the same records, by nonzero name or by value. Under
verify even names are checked by value. A line without such a partner has no correspondence. Blank
lines have no cluster records to carry. Contiguous lines that moved together share one range.

When building editing cells, a cursor reads the inspection's line, cluster,
generated flag and edit target directly from the placed segment. It keeps
the next region when checking whether two texts share a cluster. Passing
a segment whose lines all precede the requested line still charges each
skipped region to the construction limit.

A piece names a consecutive range of one run, one flow and the first of the placed lines it
uses. Its bases are relative to that flow's on the page. A reader applies each line's placement
as it reads. Adjacent ranges with the same displacement coalesce. A page merges a piece's first
style into the preceding style when equal. Style numbering across pages follows the same rule.
The first-use list of faces and glyphs on a page combines its complete runs' lists. With a
partial or unlisted run the reader visits draws instead.

Under verify, `check_page` checks each exact page through its pieces. A run can extend onto a
different page that has since changed. Only the lines this page uses are checked against this
page's current inputs. In a merged publication, the pieces stand in paint order and repeated
lines take their new offsets. The SVG and PDF writers read this view directly.

The counted work separates page matches and placed lines from `page-pieces`. The latter
counts pieces assembled, prior lines compared by value and placed lines visited to assemble
the pieces. Skipping a page leaves all three counts at zero. A page still rebuilds the
directory of pieces when its placement changes.

#### Page passes

Text that shows page numbers is composed with an assumed page for each target, then with the pages
that composition set them on ([LANGUAGE](LANGUAGE.md#link-ref)), until each reads as it was set. The
first composition gives nothing else, so a text that shows a page is asked for none of its own in it
(`litryn_native_publication_request.pages_assumed`), and a second always follows. Where the pages are
the ones assumed, what the first made of the text stands or is gone on with, now drawn ([Pending
pages](#pending-pages)), and no line is broken again. A text that shows no page is drawn in the first
composition and taken whole by the second.

Every edit takes both. More than the lines of the paragraph edited moves the pages: a space or a keep
beside it, an object's place, the line a note's mark goes to. So nothing asks whether an edit leaves
the first composition's pages as they were; each composition makes what the edit changed, at any
length. The report's `page_passes` says how many a compile ran, and `page_pass_searches` how many
paragraphs those before the last searched.

#### What each composition sets out from

A compile composes its publication once, or several times: first with a page assumed for every
target and then with the pages found ([above](#page-passes)), and once more for each
round of objects whose text wrap reaches another text. What a composition leaves of each story, its
captured result and the plans of its layout, is one value that nothing changes once it has ended
(`litryn_story_state`, `app/native_story_store.c`). The session keeps one for every composition of
the compile whose publication it last kept, by its place in that compile: its page pass and its wrap
pass.

A composition sets out from the one that stood in its own place. The second pass after an edit is
then compared with the last second pass, which showed the same pages but for those the edit moved,
and the first with the last first pass, which assumed the same one everywhere; against each other
every paragraph that shows a page would be other. So an edit that moves a line costs two edits, at
any length, and not two layouts of the text. A place the last compile did not reach sets out from
that compile's last composition. When none was kept, as for a document just opened, a composition
sets out from the one before it: the second is then an edit of the first, the paragraphs that show a
page being what it changes. After an edit of what every story reads, as the `\document`'s own
options are, no result of the last compile stands, and those of the composition before it in this
one are its results' start (`litryn_story_store.taken`); its plans, whose keys hold all they read,
are still those of its own place, where the same pages were shown.

- **A story whose every input is equal is taken whole**: from what the composition sets out from,
  from what the same place left at another stop of this compile ([Pending pages](#pending-pages)),
  or from the composition before it in this compile. Its plans go with it.
- **Any other is captured again** from its result there, its layout beginning with the plans of
  that result and lent those of the story's last layout in this compile
  ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#owned-selected-plan-reuse)).
- **Only the last composition is published**, whichever place it has. The compositions of a compile
  begin with the same records, which keep their numbers (`src/record_ids.h`) through every edit that
  leaves them, so a reader that has what one of them showed has nearly all of what another shows.
  Where a compile settles in fewer compositions than the last, the lines edited since the document
  was opened are written once more, and the places of the lines on pages those edits moved.
- **Nothing is put back.** A compile that fails, or an attempt at counts its lines show are not
  exact, leaves its own value or none, which the next compile lets go
  (`litryn_story_store_abandon`). The session keeps a compile's when it keeps the publication, its
  serialized pieces included (`litryn_story_store_commit`).
- Results equal in two compositions become one when they are kept, so the next edit in a text that
  shows no page is captured once.

`litryn.publication_page_passes` holds this: the records an edit makes in each stage, equal at two
lengths; a compile of more and one of fewer passes than the last; and allocations refused in either.

#### Not built

What is not built is [ROADMAP](ROADMAP.md#proportionate-publication)'s.

### What a shared value invalidates

A story's retained result is keyed by what it reads, so a [shared value](#shared-values) is not an
input of every story:

| The value is read by | What recomputes |
| --- | --- |
| A frame's geometry, or a paginate's page geometry | That thread's story, or that paginate's text: its key holds the resolved lengths |
| A story's own Content | That story: its key holds the values named in its declaration |
| A drawn shape, image or group in a page tree | No story: painting recomposes no text |
| Nothing | Nothing, also when the declaration is edited or removed |
| A `\style`, an artwork outside its frames’ text, or a `\let` outline (by its whole bytes) | Every story |
| A page's or paginate's paper size | The stories standing on it; every story where it is the first page's |

Keys hold the resolved value, never its spelling (`36pt` for `0.5in` keeps everything). A Symbol
sharing a value's name counts as reading it, which can only recompute more; style-level dependence is
deliberately coarse. An image's bytes are in no key: images and figures are painted from the current
inventory by path when the scene is assembled, and a figure's layout is its declared box, so changing
a file repaints what uses it and recomposes no story. A library's bytes and the set of faces are
inputs of every story (a face's identity is its position in the set). `litryn.publication_locality.*`
holds each row against the cold route.

### Update transport

Operation 19 prepares the current trusted revision without a mutation and returns
`native-sections-v2` (`LITRYNU3`); operation 6 returns complete standalone HTML, a document's first
publication. The browser application manifest (version 13) pins the worker and reader assets and names
that update; wrong versions refuse. The wire is [EDITOR_APP](EDITOR_APP.md)'s.

- **Sections** (`litryn_evaluated_native_html`): a 48-byte header (magic, then big-endian u64
  lengths of body, snapshot, packet, complete equivalent HTML and directory), the three sections,
  the page table and the directory, contiguous. The packet is [publication
  packet](OUTPUT.md#publication-packet-version-23)'s bytes. The directory partitions the sections
  and the page table into units of a kind and length: 0 never reused, 1 paint (the outline
  definitions, each placed file's picture definition, and each page's paint around its lines: its
  lead, and the rest after each line), 2 a packet unit (its identity and counts, its texts, then
  each page's, run's and line's), 3 a snapshot unit, 4 the page table, the last unit and the only
  one of its kind, 5 a line of a page's paint (its glyph run text, relative to its header, so the
  same wherever the line stands); each unit's bytes depend on it alone. A page's paint is cut at its
  lines as it was painted. A line moved from the last publication is that line's unit there, the
  rest after it likewise when its bytes are; so after an Enter only the moved lines' headers (their
  new places) travel with the changed paragraph, not every later page's paint. The snapshot (version
  8) names the publication and has a head for each story: its id, evaluation, whether it has text
  not placed, whether it is a page's header or footer (`margin`), how many targets, rows and bytes
  it has, and where its first row's source positions count from (`start`). `native.edits` holds the
  rows, a unit for each capture row in story order, and ends with null. A row is `[bytes, next,
  targets, calls, stand-ins]`, what is empty at its end left out: how long its text is; how far past
  its source positions the next row's are, below zero where they come before; each target's start in
  its text and length, a forwarded input's gap having none; each call it shows that stands in no
  other of the row: its number among the row's, how many stand in it, itself among them, and how far
  back the one it belongs to is, zero for none (a note's body is read after its mark: its calls
  belong to the mark's); and of each that stands in for a problem its number and where it is
  written, its start from the row's source and its length, zero for one in another file. No call is
  open where a row begins or ends. It so says nothing of where it stands, and an edit elsewhere
  leaves it the same bytes. The writer retains the row units by the capture's own ranges
  (`litryn_snapshot_written`). The browser holds parsed rows in a weak map keyed by the verified
  unit object, for units of identical text, frozen, and checks each once. What comes before a row is
  the sum of the rows before it, taken anew for each publication (`litrynSnapshot`): a target or a
  component is found by its number, with the story it stands in or the outermost call about it, and
  nothing is made of the others. What the page marks of calls, the one inspected and those that
  stand in for problems, it asks its reader for on the pages near the view alone. A page's section
  tag never names the publication, so a kept page keeps its tag. The producer charges the omitted
  shell and base64 to the caller's aggregate allowance, with no allowance per section; failure
  leaves output unchanged.
- **Inspection.** What the sections leave out, the source and each story's text with its paragraphs,
  items, contexts, components, mappings and calls, is read by nobody but a person who looks into the
  publication: the transcript, a chosen command's call, contexts and contributors, and the bytes of
  its source. The page
  asks for it when one of them is first opened, never as it installs a publication, nor as text is
  typed or a command's text pressed, at the publication's own address (`inspection.json` beside
  `update.bin`), and the worker answers from the publication it shows (operation 130,
  `litryn_native_publication_inspection`), with it as a complete page has it. The answer names its
  publication. The worker accepts only the publication shown. The page checks the answer's
  identity, the evaluation of each story and that its text and its components are as many as its
  rows told (`litrynInspection`). A mismatch refuses the inspection and the
  next one opened asks again. Editing continues. A host that shows another publication by then
  answers with nothing (204), and the page asks again until that one takes its place. Clearing a
  selection or retiring the page
  prevents a late answer from filling the old fields. A complete page holds it all locally, and one
  opened by itself has a button for each component, which chooses it.
  `tests/editor_inspection_browser.mjs` uses that list with the keyboard alone, and looks into
  publications after edits made while nothing was
  open, while it was, and while an answer was on its way; `litryn.publication_locality.*` holds the
  answers equal to a cold publication's.
- **Page table** (`app/evaluated_html.c`): a big-endian u64 page count and run count, then per
  run of consecutive pages in one state a big-endian u64 page count (at least one) and state word,
  no run repeating the state of the one before it, the runs covering the page count exactly: its
  size is the number of state changes, so a document whose pages are all exact is one run. Bit 0
  is *exact* (set) or *pending* (clear); bit 1 says the page's generated read-only fields (a
  folio's page count) are pending while its story text is exact; bit 2 alone says the page is
  pending with no last paint, drawn blank ([Pending pages](#pending-pages)); any other bit, bit 1
  alone or bit 2 beside another refuses. The host checks the runs (`pageRuns`,
  `apps/editor/host/sections.mjs`); the page reads each page's state from them
  (`section_head.ts`); the worker's reply refers to an unchanged table as to a plain unit. A page
  is pending when the publication left it so ([Pending pages](#pending-pages)).
- **Pending pages on the page.** The installer reads the states (`section_head.ts`) over a body
  holding every page; a table of another page count refuses. A pending page keeps the shown
  publication's section, svg and paint as they stand, marked (`data-pending`), or, when it has
  no last paint (bit 2, the shown page is another document's) or the shown publication was loaded
  whole into its frame, lacks the page or drew it under other outlines,
  shows what this publication carries, marked alike. The geometry answers a point on a pending page `pending` without a native query,
  refuses a range with a stop on it, offers no stop on it and draws no hit region, mark or match
  there: caret, selection and hover stand on exact pages only. In the editor a press on a pending page
  is its waiting press ([EDITOR_APP](EDITOR_APP.md#a-press-that-meets-pending-work)): kept in that
  page's own coordinates, the page shown busy, it has the pages completed and is taken there once
  the page is exact, before any key pressed after it; a newer press replaces it. A page shown alone
  holds such a press itself until a publication makes the page exact, a key pressed meanwhile
  acting at the caret shown. `tests/native_packet.mjs` runs the
  geometry over a pending page; `editor_publication_reuse_browser` installs a synthetic page table
  with completion held (`window.litrynCompletionHeld`), then lets the quiet session complete it and
  take the waiting press; `editor_sections_native.mjs` completes a stopped publication through
  operation 101.
- **The complete page** (not sections) is written by reference, a buffer and pieces at logical
  offsets (`litryn_native_publication_pieces`), the packet's base64 encoded only as the response is written;
  `litryn_native_publication_one_buffer` is the one-buffer control (`test_editor_response`). The host
  keeps the shell, validates every length and reconstructs a complete artifact only on a full GET.
- **Retained pages.** The worker keeps the last publication's pages (what each paints and its units
  of the packet, as records), with no fixed bound, one put in place of the
  other as the output takes its own. A unit is reused when a name of every input of its bytes, or its
  relative bytes, equal the retained ones, and the publication's segments
  (`litryn_native_publication_sections`) say which: the worker holds the segments it last sent and
  where each begins among the host's units. A segment it sent is a `LITRYNR1` reference run of its
  units; in a new segment an entry standing for the same bytes of the same unit as an entry of a
  sent segment the sections no longer hold, or for the same bytes (but a packet unit, which has none,
  by its unit alone), refers to that entry (so lines an
  Enter moved are their units there), and the rest are literal units straight from the
  segments' entries. With no sent list (its allocation failed, or none was sent) the sections go
  whole. Opening a document resets the transport before the last session goes, so the new
  document's first sections are sent whole, never matched against another document's units
  (`sections_across_sessions`, `test_editor_response`); a failed allocation of the transport sends
  whole sections now or next (`section_transport_allocation_failures`,
  `test_publication_locality`, which resolves every response as the host does and compares it with
  the whole sections). Under `verify` the worker compares every reference with the whole last
  sections and stops on a difference.
  The packet units' bytes are the publication's inspection and interaction records encoded, so those
  of the pages have their lengths alone: a reference needs no bytes, and a unit written literally is
  made from the current publication's records as the writer reaches its entry
  (`litryn_native_publication_entry_bytes`), which reads its page's records and, through a page,
  reads them once. A whole response and verification read every page's, one after another, so the
  packet never stands whole in memory. The SVG writer hands each page over as it finishes it
  (`litryn_text_svg_paging.page`), so no SVG of all the pages stands beside their records. A unit's
  bytes are only ever its own publication's: a render is never replayed, and a render of an older
  revision is refused. Under `verify` the units have their bytes from the start, and one taken from
  the last publication must have those its records make now, or the render is refused.
- **Reference runs.** A `LITRYNR1` directory has 16-byte entries: a literal unit's kind and length,
  or a run (1 + the index of its first unit in the host's last sections, kind 0xFFFF, a count of at
  least one) of units consecutive there. A unit is compared with the host's next one before it is
  looked up by its bytes: many units are alike (what closes a line, a page without paint), and only
  one that is sent, or that stood elsewhere, cuts a run. The host refuses a zero reference or count,
  a run past the last sections (checked before arithmetic) and a nonzero reference under another
  kind (`tests/editor_sections.mjs`), and keeps sections as columns of kind, start and digest
  (`apps/editor/host/sections.mjs`).
- **Transport.** An update GET ends in `update.bin`; the response names destination document, revision
  and publication, exact length and an artifact digest (SHA-256 of header, directory and each unit's
  SHA-256, so a retained unit is hashed once). The host hashes arriving units as it resolves
  the directory. WebCrypto computes the artifact digest once over the resolved root. The
  protocol stream keeps the request pending through that read and discards a late result
  after close. The browser independently verifies the same root. The browser names in `X-Litryn-Base` the newest
  publication it holds verified; when the host delivered it (the last four), it may answer
  `application/vnd.litryn.sections-delta-v1` (`LITRYND1`), copying base ranges whose unit digests
  match and carrying the rest. The browser accepts rebuilt sections only when their digest matches;
  anything else receives complete sections. `LITRYN_PUBLICATION_SEGMENTS=off` sends every packet unit
  literally. A typed command's exchange carries its update as its last part
  ([rendering ahead](EDITOR_APP.md#rendering-ahead)); the host has one current artifact and at most two
  transfers, on loopback, uncompressed.
- **Installation.** Only body and snapshot become strings; the packet stays a byte view (`bytes-v1`)
  until import. The page holds a publication's units as columns, as the host does
  (`section_units.ts`): each unit's start, kind, digest, key and decoded form.
  The directory reader (`section_ranges.ts`) matches the first unit of a copy by its byte
  interval and kind. It can reuse subsequent entries where the delta copies both their
  directory entries and all their payload from the same consecutive base units. It clips
  to both copies and the remaining unit counts, including empty units at the boundary.
  `sharedEntries` counts entries whose lengths and kinds this proves after the first.
  The reader passes consecutive matches directly to verification, including adjacent
  matches proved individually. Verification includes the complete directory and every digest in order.
  A unit a delta copied
  whole from a unit of the verified base, at the same distance into the copy and with the same kind
  and length, is that unit: its digests are copied by run, and its key and decoded unit are the
  base's own objects, so verification and decoding hash, decode and allocate only for units that
  arrived (a packet unit, a view of the sections, only while the delta moved none of the base's
  views). When most of the sections arrived (complete sections, or a megabyte or more), a unit that
  arrived equal to a base unit takes its text by key. `tests/editor_sections.mjs` requires every
  delta's units to equal a cold verification and decoding of the complete sections. A page whose
  verified paint units (its lead, lines and the rest after each, in order) and viewport match
  the installed paint can stay unread. In the same resource namespace, the definitions unit's
  key proves the outlines. If that key changed or is absent, each outline the page used must
  still have exactly the same path. The prepared paint holds its own keys even while shown
  pending. Without equal keys the reader compares the joined bytes. The section tag and
  interaction evidence are checked separately. Each publication is a new reader
  generation loading changed runs of lines ([OUTPUT](OUTPUT.md#loads-of-changed-runs)). Adoption keeps the
  synchronous contract: nothing changes source or activates old interaction.
  `LITRYN_PUBLICATION_UPDATE=full` requests full HTML, the same-build control; values other than
  `sections` and `full` refuse startup.
- **Source deltas.** A reply carrying source names it, with its list of
  [problems](EDITOR_APP.md#problems) (`sourceName`); the transport sends the newest it holds as
  `X-Litryn-Source`, and when the host remembers it (the last eight, an edit's reply and its pages'
  at each revision, `apps/editor/host/source_delta.mjs`) the reply carries `sourceDelta`: base, a
  byte range and its bytes, a UTF-16 range and its projection, both lengths, and the atoms
  (EDITOR_APP "Source projection") between the ones kept of the base's at each end, the end's moved
  by the change in units and bytes. In place of `problems` it carries `problemChanges`, those of the
  worker's reply, or neither where none changed; against any list but the one those follow, the
  whole list. The transport (`apps/editor/src/source_delta.ts`) reconstructs all four and refuses a
  delta against a base it did not send. The page uses the host's bounded piece sequence for the
  source bytes. Atom boxes read their spelling by range. Reading a snapshot's complete `source`
  joins and encodes its bytes once, shared with replies keeping those pieces. Replays, the state
  route and the service worker get whole source. Arbitrary bytes and split surrogates rebuild
  exactly (`tests/editor_transport.mjs`, `tests/editor_update_host.mjs`); `LITRYN_SOURCE_DELTA=off`
  sends source whole.

### Pending pages

A publication may be asked for some of its pages (`litryn_page_demand` in `src/text_display.h`, the
session's `litryn_live_native_policy.demand`; without one every page is exact) and leave
every other page *pending*. The demand names the pages to build and the pages to keep: one that
needs no work is exact only where it is kept, so the records of a page far from the view are let go
([The pages kept](#the-pages-kept)). Where several texts stand, a page is pending while one of them is
pending there: a text taken whole leaves its pages exact wherever they lie. Composition and
placement stay whole: the page count and every keep,
widow, break and anchored placement are the whole story's. Only what is read off the lines stops at
the last line of the last exact page. Glyph geometry gives the display the ranges on each page
and the cluster counts. `litryn_text_display_stop` chooses the exact pages from those ranges,
the request and any placements proved from the previous display. Geometry builds those pages
(`litryn_glyph_geometry_view.built_pages`). The same choice governs the display records,
outlines, gaps, inspection regions, editing cells and paint. A pending page holds no
records, so no later capture takes any from it, and no lines: the indexes, the scene and the packet
have its size alone. A text's own indexes number an exact page's lines as its display does, passing
over those of the pending pages between (`litryn_page_rows_pass`); a publication's number the lines
it has.

A pending page has no page record. The seventh count of `pageReuse` gives the number pending.
Geometry can leave its lines unplaced (`litryn_glyph_geometry_view.unplaced`). The composition
ranges (`litryn_glyph_geometry_view.placed`) still give line numbers, paragraphs, text and
frames (`litryn_text_display_page_held`). This lets `explain` say why a paragraph stands where
it does, even on a pending page. When built, the page can take its place in a later row match.
A figure, a paragraph with malformed bytes and one a stand-in is marked at have no place on it
until it is built. Two things are read of lines beside the exact pages' own
(`litryn_text_layout_request.places`). A paragraph box with `box-width: text` and a line on an exact
page is as wide as all its text: its other lines' composition says how far they reach, and no page
is placed for it (`litryn_glyph_geometry_view.reaches`). Each paragraph's reach stands in a
persistent sequence with the sums of its blocks, and only a paragraph composed or measured anew is
read again, so a letter in a long text asks its own paragraph and the sums. A page that shows a table's header or
footer rows again brings the page they stand written on: it is built too. A glyph run with a line on
an exact page is made whole, so the page it goes on to is placed. A turned cell's lines, and those of
text on a path, are placed and turned with their page like any other.

A pending page has its own packet unit alone, which says its size and no line, and the next
publication refers to it instead of sending it again; its paint is the record the page of its number
was last painted as; the page table marks it pending. A pending page never paints less than it last
did: the glyphs that record draws and the pictures it places are defined as long as a page shows it,
whatever is placed and whatever faces the document has now ([OUTPUT](OUTPUT.md#outline-backend)); a
picture's definition is one unit, so the wire refers to the one already sent. A page past the stop
that the capture takes whole from an exact page of the story's last capture (its geometry and
records referenced, not built) is exact too, at no cost: an edit that leaves the later pages as they
stood, such as a character typed inside a line, leaves none pending and needs no completion. When
the pages an edit changed end before the last page and every page after them is taken whole, as when
a typed character's paragraph runs on to the next page, every page is exact: the capture builds the
changed pages alone, as a whole one would, and leaves none for a completion to build again. A kept
story result serves a request only when the pages asked for are exact in it and it holds few enough
of the others. A stopped result holds the whole story and only its exact pages' geometry. The next
capture reads the story's last result, stopped or whole, for every stage: realization, view,
composition, semantic lists, placement sources, logical targets, page and line matches, geometry and
the moves of its pages and lines. There is one choice of capture. A pending page of it offers no
records, so a page the new capture needs there is built; an exact page outside the changed
paragraphs can supply its placed lines from that display when the plan generation, line ranges and
box agree. Its composition keeps a patch from the one before it composed across the builds between
(`litryn_line_compose_patch_from`). This gives the same proof as its own patch. A burst of keys
after one that left pages pending captures each like the first. A pending page's paint stays the
last publication's, or is blank. Output never shows or keeps the pages it reads: it takes those
exact in the publication shown and composes the others as a view that scrolls would, some at a time
(at most 32, or a sixteenth of the document's when that is more), each part let go once it is read,
and for an SVG its page. The Files window's use of each picture and font is read the same way. What
the document says of itself (its labels' places, outline, structure and page sizes) comes from the
publication shown, which holds it for every page, pending or not. HTML and EPUB take their text from
there too, and from the pages only their pictures and the characters set in each face. An output's
bytes are the same however its pages are divided.

A completion uses operation 101 `complete`, a sections publication of the current revision with a
new identity: of the pages near where the page looks. Once the session has been quiet for 250 ms (no
input, request, render or query waiting, no press, drag or crop under way on the canvas and no
selection being dragged, which a new publication would end, and no field of the publishing controls
in use, whose fieldset work in flight disables, taking its focus), the page asks for those near it,
if one is pending at most four pages from the view or in the Pages list (while the session is not
yet quiet, it looks again 250 ms later, since not every end of activity starts the wait again). It
asks once for each publication and place it looks at (`core/session_completion.ts`). If the
publication is installing when the wait ends, the session waits once for installation to end and
reads the pages then shown. A new edit restarts the quiet period, and finishing an installation
cannot shorten it. A page left pending that the view holds does not wait for the quiet: the person
sees it and may press it. Once the view has stood still a frame after an installation, a scroll or a
change of scale, the page tells the editor. As soon as nothing else waits on the session, the editor
asks for a sections publication of the current viewport. The publication states the view again, and
the pages near it follow once the session is quiet. A batch runs between requests, so input waits at
most for the one in flight, none of it refused (EDITOR_APP "One keyboard owner"); a batch answered
while a gesture begun after it was asked is under way is installed when the gesture ends, so the
gesture keeps its publication; and a completion the page no longer shows is never installed. A
publication of the revision shown keeps the caret where it stands when each of its stops holds the
same place, rather than taking the edit's relocation again, so a press waiting on a pending page
stays where it was taken; a caret the person took away (Escape, a press on no text, Document
Settings) it leaves away. Preflight, Export and the Files window, which read the publication whole,
wait until the page shows the current revision's with the session idle (`pagesCurrent`), on the
session's transitions and the installation's end, never by looking again; Preflight and Export then
wait for the graph that publication's showing reads; a publication on its way to the page, or a
read, never disables them. No read takes a page control or tool away while its graph is the current
source's, and a control's change asked while the graph of its source is read waits for that read,
never refused for it. Show on Page waits for the publication its place was found in to reach the
page. Show on Page and going to a place on the page wait only for the revision; when the place is on
a page still pending, they request its page and retry the lookup against the new publication. The
caret's position within the page is unknown until then. For a destination below the view, the least
scroll that shows it may bring in up to one viewport of preceding pages. A destination above can
expose following pages. The same request includes these neighbors, found by binary search on the
displayed page bounds (`app/native_viewport.js`). This keeps a second request for visible pages out
of the way of the next key. A waiting press or movement key asks only for its page, one that goes to
a text's edge for the pages the edge may stand on (EDITOR_APP "The caret"). Saving reads no page and
does not wait.

The exact pages are a set, and a key makes no other page exact. They are the publication's pages,
each exact in every text that stands on it:

- the viewport's pages (the request's viewport words) and the pages the request asks for (its ask
  words: a page the person is taken to before it is shown), and for a completion the pages kept;
- the page of the edit's end and of each caret end (both pages where it is one paragraph's end and
  the next one's start; with blank lines between those two, the first one's and the last one's too),
  and the page after it where that end stands on its page's last line, from which the next key may
  reach it;
- the page of the last word of what Undo or Redo restored, where the caret stands when it has no
  place of its own ([EDITING](EDITING.md#undo-and-redo));
- of the pages kept, every one that the last publication of the same revision, files and trust had
  exact, and every one taken whole from an exact page of the last capture, at no cost;
- of the pages kept, every one when pages holding lines are taken whole after the last page the edit
  changed: the edit has come back in step before the text's end, and only the changed pages are
  built. A page that was pending before the edit is not one it changed: while there is one, the pages
  between stay pending, also where a later page is exact, as the last page is that holds a table's
  footer rows, shown again on the page in view.

<a id="the-pages-kept"></a>**The pages kept** are those the person may soon see or act on: eight on
either side of the viewport (the protocol's `near_pages`), those the Pages list shows, and the two
the selection starts and ends on (the request's list and selection words). A page outside them that
is asked for is built and let go by the next publication. So a session's memory follows what is
looked at: a page let go keeps its size, its place in the text's composition and its last paint. The
editor's copies of what a publication holds are let go alike (`app/native_copies.c`), and a result
with more pages than are kept is captured again, taking the kept ones by reference. A view that
comes within four pages of a pending one has the pages near it completed, before the person reaches
it. A selection dragged onto a pending page goes on as a press with Shift there: it waits for that
page and then follows the pointer (`dragPoint` in `app/evaluated_preview.js`).

The stop uses the placement proof only for the generation that produced the previous display.
Without it, the stop asks for the pages the request needs. Matching the exact rows after
placement cannot make a pending page exact.

The pages between them stay pending (`litryn_text_display_view.pending`, the pending pages before
the last exact one; `litryn_glyph_geometry_view.pending` holds their geometry unbuilt), so a key far
from the viewport makes exact the viewport and the edit's page, not every page between, however many
texts stand on them. The edit's and the caret's offsets are byte offsets of the session's Source
(`litryn_native_publication_request.exact_sources`): a story's display finds the lines holding each
one's logical position through its mappings of that Source (an offset in markup takes the text
before it, and so does one past the last word of the text it is written in, behind the brace that
ends a format or the text; one outside the story's own origins adds none). What was restored may
hold several texts: its place is written in the last of them to begin, and in each that one stands
in. A story looks for them only while some page would be pending, or where other texts stand on its
pages: it then names the pages they need (`litryn_text_display_view.sourced`), and every text there
is asked for them (`litryn_native_publication_request.shared`). When a text composed earlier left
one of them pending, the compile composes again asking for it, the stories that hold what they are
asked for kept (`litryn_native_publication_shared_exact`); past two such compositions every page is
made exact. When a deletion leaves the old viewport beyond the end, its window requests no pages.
The caret, explicit requests and pages taken whole still apply.

A pending page's line may be read before an exact one: a note set at an exact page's foot is read
after its paragraph, which runs on to a pending page. The exact lines then keep their reading order
by rank: each exact line's order (`litryn_line_box.order`) is its rank among the exact lines'
orders, so they run over the exact lines alone, as every reader of a stopped display requires, and
the stop stands.

A page asked for that shows rows of a table again whose own page is not built counts as pending
(`litryn_native_page_whole`): a page brings the page of its rows, and that one brings no other. A
pending page with no last paint to keep, as on a document's first publication, past the pages an
edit adds, or after the font resources changed, is *blank*: its section and an empty page of its
paper's size (`litryn_page_body.states`, page state bit 2), so it stays blank until it is exact. The
snapshot's `pendingPages` states the pages left pending, the compositions made again for a page
another text's sources need, the blank pages, and the pending pages' lines glyph geometry left
unbuilt.

Oracles: under verify, a stopped capture equals a whole cold one on every exact page (display
records, with the cold one's exact-line orders ranked the same way, `litryn_text_display_prefix_equal`;
regions, cells), and every exact page is painted, one whose record was taken too, and
once more by the reference writer, from records copied into one view and with every line written
anew, all to the same bytes. `stopped_equals_whole` (`test_glyph_geometry`) builds glyph geometry
stopped at every
page: it numbers every cluster as the whole build does and builds its pages as it does; told of the pages left pending, it places each built page and each line read elsewhere as the
whole build does. `broken_boxes_reach_their_other_pages` (`test_publication_locality`) paints a page
in the middle of a box, its other pages pending, as the whole session does.
`pending_pages_hold_no_lines` compares a stopped publication's lines with the whole one's page by
page, and what each says of why its paragraphs stand where they do.
`a_moved_view_keeps_the_exact_pages` moves a text back by Undo with the view at its end and at its
start, goes on to the other, and finds the caret on the text's last page each time and every page
once exact still so; `a_text_in_error_keeps_its_exact_pages` finds the same of a text that is laid
out anew each time.
`pending_pages_keep_their_paint` (`test_publication_locality`) checks exact pages
against an always-whole session, pending pages against their last paint, and the publication made
whole again against a cold open; `pending_pages_keep_their_pictures` checks that every picture a
pending page's paint places is defined after the only other use is deleted.
A display holds the chunks of the text its composition was made from
([The text's chunks](#realization-by-chunk), charged to the realization's storage), so a reveal maps
a source position to its place in the text the display was made from
whatever has been made since. The display holds them together with the composition lines
that place those positions. Each must use the display's record allocator or the story's chunk
allocator known to outlive the display. This also covers a story that ran a script. Its pages
remain private to this publication, and holding the chunks grants no edit authority.
The whole control without stores can walk every stop. With pending pages even that route needs
the chunks for Find and Show on Page, as checked by
`an_asked_page_of_several_stories_is_exact` in `test_publication_locality`.
The chunks' positions ascend but where the notes' bodies turn back. A position is found by halving
each such run to the last written chunk at or before it, and reading that chunk and those the
sequence flags as reaching past the next one (a note's body around another note).
A byte after a note's mark is thus the text's, for a reveal and for the page an edit or caret
there makes exact. Empty paragraphs can share one logical offset across many pages. Each part states
its marker's place in the main source, found by the same halving.
A unique start names the input paragraph and hence its composed line. Both Show on Page
and the exact pages of an edit use that line, so the first publication after Enter includes
the caret even on a newly added page. Verification checks the result against every paragraph
and placed line. Markers add no written mappings and the page's stops still decide authority.

A sequence stands for each
display alive, sharing every block an edit left alone: at most three publications are held at once
(the shown one, the candidate and the
one being prepared), a story store's kept result being one of theirs, so a story holds at most
three sequences.
A retained story proves its current source against the exact pages it painted. Recapture borrows
that display's pending flags only for the call. The replacement still has to match the scene.
Recapture begins with the plans the story's capture left, which the publication holds by reference:
later compiles and a font change replace the session's while the publication stays.
`retained_story_plans` (`test_native_paint --scene`) gives up a composition of a different page
width, then makes a story current after the session's store is gone.
The locality tests fail a publication after composition, retry and compare both the output
and the following edit's page reuse with a successful run.
`stopped_object_read` moves the story by editing a preceding text and compares its object and
source range with a whole session before the remaining pages complete.

`exact_pages_follow_the_edit` holds the stop to the edit's page past the viewport and to a second
text's edit, `exact_pages_are_a_set` makes exact only the window and an edit's page far past it, for
a first key and a second, and completes the set equal to a cold open, `taken_pages_stay_exact` leaves
no page pending after a character typed in place, keeps pages pending past a typed character while
they are, and completes them equal to a cold open. `pages_far_from_the_view_are_let_go` opens two
texts whole, types, brings the view elsewhere, completes and shows a list of pages: each time the
pages kept alone are exact, the others are painted as they last were, and the session holds less.
`burst_then_completion` compares a split, individual keystrokes and a replacement
across the break with a whole session and a cold completion, and checks when realization, view
and targets are reused. `repeated_rows_bring_their_page` asks for a page that shows a table's rows
again and finds the page they stand on built with it. `stops_beside_notes_and_before_a_paint` holds
the stop of a note read after its paragraph, and leaves the pages after a first publication's stop
blank, the stop standing when an edit adds pages.

`tests/editor_pending_examples.mjs` runs every example but the capacity one through two worker
sessions sent the same edits, one stating a viewport that moves and the other never stopping: each
exact page is painted as the whole session paints it, the pages in view are exact, and a completed
publication's packet bytes are the whole one's. `tests/editor_sections_native.mjs` counts the units a
key sends with pages pending, far from the view and in it: the changed line's and what every
publication sends anew, never a page that stands as it was nor a pending page's own packet unit again;
and that a key which brings a new last page leaves it blank and sends no more than other keys that
move pages. `tests/editor_pending_pages_browser.mjs` holds the completion while keys, presses and
another document meet pending pages in the browser.

## Images and project bytes

### Images: file, natural size, fitting and cropping

An image's [file](LANGUAGE.md#image-files) supplies its bytes and natural size; placement, a clip or a
mask never changes its identity or bytes. The natural size is the file's pixels at their stored
resolution, else 72 ppi (also when only an aspect is stated): a PNG's `pHYs` per metre × 0.0254; a
JPEG's JFIF density per inch or per centimetre × 2.54, else its first Exif APP1's IFD0 `XResolution`,
`YResolution` and `ResolutionUnit` (2 inch by default, 3 centimetre), else its first XMP APP1's
`tiff:` properties; a TIFF's IFD0 by EXIF's rules. EXIF orientations 5 to 8 swap axes, pixels and
resolution, and the picture paints turned, so an upright phone photo is placed upright. A PDF page's
size is its box (`pdf-box:`, crop by default) intersected with the media box, after `/Rotate`, in
points, exactly; an SVG's its `width` and `height` (CSS pixels of 1/96 inch when unit-less) or
`viewBox`. Bounded header readers in core read these when the graph locates the file, never from
source claims; a header that does not read is 3064.

An image is sized as [LANGUAGE \image](LANGUAGE.md#image)'s "Placed pictures size alike" says,
exactly, and a box, fit and crop are its group's (`width`, `height`, `fit`, `content-align`,
`clip: bounds`): a 1000 × 500 image in a 300 × 300 group is 300 × 150 under
`contain`, 600 × 300 under `cover`, 300 × 300 under `stretch`; a crop is the image's placement behind
its group's clipped box. The editor writes exactly these: **Crop** edits the image's group when the
image is its only child, its transform at most a translation, with no mask and no clip but `bounds`
(the window's corner the group's `x`, `y`, its size the box, `clip: bounds` written, `fit` and
`content-align` removed), else wraps the image in a new clipped group in one edit; **Fit** (contain,
cover, stretch, a content-align) writes the fit of the image's only-child group with a box, else makes
the image's rectangle a box and moves the image to (0, 0); None removes fit and content-align; **Fit
once** writes the fit as the image's own `x`, `y` and `width` and removes the group's fit. Dragging an
image its group fits moves that group; resizing there refuses. Refusals name `no-fit`, `relationship`
or `coordinates` (a crop under a fitted group) besides Layers' own. An image has no adjustment field;
capturing an adjusted copy in the editor is not implemented.

### Immutable image paint

The graph admits `\image` with its file, identified by the SHA-256 of its exact PNG, JPEG, TIFF, PDF
or SVG bytes; bytes that are not what the name's extension says do not read. Bounded readers in core
read each format when the graph locates the file, so the graph and the decoder refuse alike, at the
image naming the file:

- **PNG** (`litryn_png_profile_read`, every chunk header to IEND, no CRC or decompression): an animated
  PNG 3219, `cICP` 3220; a malformed or repeated `gAMA`, `cHRM`, `iCCP` or `eXIf`, one after the data,
  a misplaced or misshapen `PLTE` or `tRNS`, a depth its colour type lacks or an unknown critical chunk
  3064; bytes ending before IEND 3215, after it 3216; CRCs and compressed data, checked by the
  decoder, 3216. libpng makes every form straight 8-bit RGBA and is handed only IHDR, PLTE, tRNS, IDAT
  and IEND.
- **JPEG** (`src/jpeg.c`): baseline, extended sequential and progressive Huffman at 8 bits, 1, 3 or 4
  components, integral sampling 1 to 4, restarts; grey, YCbCr and RGB decode exactly as
  libjpeg-turbo's ISLOW path (`tests/jpeg`), CMYK and YCCK with Adobe's inversion when an Adobe marker
  is present. Other codings, two components, fractional sampling, a DNL height and four components
  without an Adobe marker are 3092; truncated data 3215, other corrupt data 3216. The image is its
  bytes through EOI.
- **TIFF** (`src/tiff.c`): IFD0 and every strip and tile checked against its compression without
  allocating (cut 3215; a form or compression not read 3221 to 3223; damaged data 3216), decoded a band
  at a time; its preview is one 8-bit PNG per digest written by core's compressor.
- **Colour** is decided once (`litryn_image_colour_read`) for graph and output, matching what Chrome
  and Firefox show: *device* for untagged samples, `sRGB`, a profile that is sRGB by its colorimetry
  (never its name), a `gAMA` alone within 5% of 1/2.2, or `cHRM` without `gAMA`; *ICC* for any other
  usable profile (`iCCP` overriding the chunks beside it); *calibrated* (`/CalGray`, `/CalRGB`) for a
  PNG's `gAMA` otherwise. A profile is usable (`litryn_icc_judge`) when complete and in bounds,
  version 2 or 4, of an admitted class and connection space and matching the samples' components, an
  `iCCP` inflating to exactly its stated size; otherwise 3093. A zero `gAMA` or a `cHRM` making no
  colours is 3218. Orientation is EXIF tag 274, 1 when unreadable.
- **Placed PDF pages** (`src/pdf.c`, its inflater held to the pinned zlib by
  `litryn_pdf_inflate_tests`) are read, never rendered or repaired: cross-reference tables and streams,
  updates, object streams, Flate with PNG predictors, the page tree with inherited resources, boxes and
  rotation. Refused: unreadable structure 3097; encryption 3098; another filter or predictor where it
  decodes 3099; annotations 3100; optional content 3101; a reached font neither Type 3 nor Type 0
  naming no embedded file 3102; a page past the document's 3103; a stream inflating past 1032 times its
  bytes, 32 levels of nesting, 64 sections or 64 page-tree levels 3104; a version after 1.7, a user
  unit other than 1, a rotation not a multiple of 90, an external stream, a box number with more than
  nine decimals or resources reaching the page tree 3105; a bad `pdf-page:` or `pdf-box:`, or either on
  another format, 3106.

**Pixels are decoded only where read.** Admission decodes a PNG or JPEG whole to check every byte and
keeps no picture: a PNG streams through one row buffer and traces a transparent one's outline per row
for `wrap: outline`; a JPEG is checked without samples. PDF output decodes what it cannot pass
through; an effect over a transparent PNG keeps its pixels by digest; SVG and the preview embed bytes
and decode nothing. A row stream equals the whole decode (`litryn.raster_png`).

**Output.** PDF writes each file once, one XObject and profile per digest, every use naming it. A PNG
whose rows can be shown as stored (not interlaced, no alpha, no `tRNS`) is its own zlib stream with
predictor parameters, a palette as `/Indexed` filled with black to its depth; any other PNG, a TIFF and
every effect raster are written from their samples with a soft mask only where some alpha is not
opaque, rows filtered by PNG's minimum-sum rule and deflated by core
([OUTPUT](OUTPUT.md#pdf-output-size)), grey as DeviceGray (`native_png_pdf_samples`,
`litryn.image_fuzz`). A JPEG is embedded through EOI as `/DCTDecode` in its device space or profile
(`/Decode [1 0 1 0 1 0 1 0]` for Adobe-inverted samples). An orientation is an exact matrix in both
writers, SVG raster images carrying `image-orientation:none`. A placed PDF page is a form XObject (its
box, rotation as `/Matrix`, resources and content with filters untouched, drawn from a fresh graphics
state), every reached object copied and renumbered, no page dictionary, annotation or structure
copied; SVG and the preview draw its box crossed, with the file's name, the page and "placed PDF pages
paint in PDF output only". The preview holds each PNG or JPEG once as a `<symbol>` named by its digest
(`litryn-image-` and the hex digest) in `#litryn-pictures`, each placement a clipped `<svg data-image>`
using it, so an unchanged file is never sent again; every other output embeds each placement.

**Ownership and acquisition.** The publication borrows the resource bank during construction and keeps
each used resource for the scene's life; missing or ambiguous identities refuse, as do builds without
the optional image provider. Image paint has no text-edit authority. The image planner stages exact
create and update transactions (Crop, Fit and Fit once act on the group; Delete is the page tree's, a picture's taking the group
that holds it alone),
changing only unequal values. The live session stages a file with its mutation, checking identity and
placement before the journal reservation; there is no bound on pixels, sides, memory or size (an
allocation failure is 3217, size arithmetic checked), nothing external is fetched, and resources stay
until document replacement so Undo can restore references. The bytes become a project file at
`images/` plus all 64 lowercase hexadecimal digits of the SHA-256 digest and the format's extension.
A placement reuses a file the document already names for those bytes. If another file occupies
the new path, the placement fails before the edit and leaves that file intact. Receipts include
every byte; identical replay reacquires nothing, a changed payload refuses, and acquisition never grants
trust. The editor's image tool and a supply refuse a file naming its problem (`refusal_problem`); a
missing file is supplied by path under **File → Dependencies**, with no revision or history step.

**Open with files.** Project Open, examples, starters, the SDK's `openProject` and recovery open the
exact source with every file at its path in one transaction (operation 86), each file through the same
bank and decoder, replacing the document only when every file is admitted. An image whose header
does not read (3064), a path no declaration admits or named twice, files past the session's storage
or decode memory (3217) refuse the Open, naming the file. An image whose header reads but whose
decoder refuses it, and a font that is no usable font (3028, 3250 for colour or bitmap glyphs), are
held with their problem (`litryn_library_bank_hold_asset`): each image naming the file is left out,
and each face naming it sets nothing, its text taking its family's other faces, else the next family
of its list, else the default one (LANGUAGE "Problems and their stand-ins"). No lookup runs Lua or adds history, and a
new editor inherits no consent or publication. Each response carries `files_generation`, changed when a
file is supplied, replaced or acquired; recovery copies every file the session holds (those only Undo
or Redo name included), project save the files the source uses.

### Source-first project bytes

The file owner defines project version 5: `project.json`, exact `source.litryn`, `profile.json`, and
hash-named `fonts/<sha256>.ttf` (at most four, the profile's faces), `licenses/<sha256>.txt`,
`libraries/<sha256>.litryn`, `assets/<sha256>.<ext>` (png, jpg, jpeg, tif, tiff, pdf, svg, ttf, otf,
ttc, otc, icc, icm) and `catalogue/<sha256>.ttf|otf`. A library's or file's manifest row adds `source`,
the exact path its `\use`, image or font names, so a project carries the document's closure. The
manifest lists exact sizes and SHA-256 identities. The optional `.litryn-project` transport is
canonical UTF-8 JSON of the same entries in base64, with no compression, scripts, cached paint,
workspace state or trust.

- **Release faces.** A project also carries each face of every [catalogue](LANGUAGE.md#font-catalogue)
  family the document names and every release fallback family its text needs, and the maths face when
  it holds maths (`release` in the Dependencies listing, operation 75): each `catalogue` row adds
  `source` (the face's path under the release), `family` and `version`, and `licenses` holds each
  carried family's licence once. Saving reads those files as the host serves them, checked by digest;
  one that cannot be read refuses the save, naming the family. On Open, a carried face of this
  release's path and bytes is used without a fetch; one of another release is named in the Open
  message and this release's face used. `litryn compile` reads a carried face of this release in place
  of `--font-catalogue`'s or `--font-bundle`'s, and the carried maths face when no `--math-font` names
  one; another release's is a warning naming family and version.
- **Admission.** Paths, counts and sizes are checked before copying or decoding, then every byte
  identity. Duplicate or case-colliding paths, unknown fields or field order, noncanonical base64 or
  JSON and unlisted entries refuse; libraries, files, sizes, the profile, the manifest and the transport
  have no ceiling. Another version refuses, its source still extractable; missing declared dependencies
  stay explicit. A matching profile and every declared entry are required for complete admission. The
  byte owner touches no filesystem and evaluates nothing; `cli/project_reader` is its C peer for
  `litryn compile`, reading `profile.json` only to tell faces apart. A reopened project imports no
  trust, workspace, history, readers or publications. Capture refuses after an export completion has
  released pending source work, and a late completion never marks a replacement saved.
- **Profile.** `profile.json` declares layout contract `native-live-v1`, the engine's input identity,
  defaults and overrides, font hashes and instances, hyphenation data, portable Lua admission and
  explicit trust. CMake records a sorted SHA-256 fingerprint of first-party sources, provider sources,
  manifests and generated data; compatibility requires exact fingerprint and profile bytes, and nothing
  migrates automatically. A matching identity is not proof of geometry equality. The profile's faces
  are the pinned Tinos family, the default one of every document; the faces its
  [`\font`](LANGUAGE.md#fonts)s declare are carried under `assets`. Open uses the host's immutable
  font owners, never system fallback.
- **Directories.** `tools/project.mjs` reads and writes unpacked projects through held directory
  handles with no-follow admission, bounded sizes and exact manifest checks; `.git` is ignored,
  symlinks, special files and nested or unlisted paths refuse, outputs are flushed before exclusive
  publication, existing destinations are never overwritten, and unpack publishes its manifest last (a
  failure may leave the new incomplete directory, never removed recursively). The adapter is
  Linux-qualified; the byte format is portable. Browser recovery keeps exact source, profile and image
  bytes within its allowance; incomplete records are source-only.

### Canonical layout facts

The private scene query emits `LTF1LE` version 1 from the current scene and its original source and
graph, checking every story against its owner proof first; it neither evaluates nor recomposes and
grants no authority. Fields are little-endian u64 words (Q31.32 in their u64 form), length-prefixed
UTF-8 identifiers and exact resource bytes: counts of pages, stories, frames, graphic and image
records, painted lines and fonts; each font's bytes and face, UPEM and glyph-count identity once; page
and frame ids, exact lengths and threads before story text and its line, cluster and glyph records; a
separate line order for paint; shapes and images with ids, interleaving, colours, digests and exact clip
and placement. Namespace tokens, source offsets, permission mappings, timings and allocator statistics
are excluded; unused declarations are not painted geometry. The caller bounds output and owns the
allocation; failure leaves the previous output. The session query needs trust, the current revision
and the adopted complete publication, refuses staged, stale or selected-story snapshots, and does not
prepare, adopt or touch history; it is not part of typing or checkpointing. The
[publishing SDK](PUBLISHING_SDK.md) exposes it. The resolved four-page project's facts and proofs agree
across Linux GCC and Clang, LuaJIT and PUC Lua, C/UTC and Danish/Pacific-Auckland environments without
ambient fonts, and browser Wasm in Chrome and Firefox; other operating systems are unqualified.

## Limits

The editor journeys in [STATUS](STATUS.md#validation) own what is verified. Physical key-to-photon,
continuous pointer-drag smoothness and all-device tail latency are not established. System HarfBuzz
is accepted only at exactly the pinned 14.5.0, and no validated machine installs it; vendored 14.5.0
is the supported route. Desktop IME, manual OS Save As, browser zoom, hosted Actions and other operating systems are unrun.
Enlarged translucent-image resampling, commercial print and tagged output keep the limits
[OUTPUT](OUTPUT.md#pdf) states.

- **Composition capacity.** No paragraph search allowance refuses composition; memory bounds a
  document ([EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md)), with no silent composer downgrade or larger
  retry. Paragraphs of one measure inspect only predecessors that can still fit (with
  `hyphenate:true` too); optical margins keep each start within a window of lines
  ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#window-of-lines)). In a story of unequal measures,
  expansion or tracking inspect every predecessor and destination pair, so a long paragraph there takes
  time growing with the square of its candidates, and threading across frames of differing measure
  keeps one search state per reachable placement until the last measure change; choosing the line
  composer is the explicit, undoable repair. Beside a text wrap, a paragraph that provably cannot meet
  the wrap or a measure change merges those states, so a wrap on any page costs about what the story
  costs without it. List items and indented paragraphs use their composer at their own measure; a
  marker is one line.
- **Page tree.** 15 levels of group with a leaf as the 16th; a drawn outline's 4,096 segments within
  ±4096in; a boolean's 16 operands at depth 8; PDF forms 64 deep at PDF export; the effect raster's
  arithmetic (3133).
- **Not implemented**, each refused where written: a boxed block in a boxed block or a quarter-turned
  cell; the anchored-object and wrap combinations under [Objects in text](#objects-in-text); a list in
  a turned cell and the turned-cell cases of [Tables](#tables); a story read partly on non-printing
  layers.

## Dependency categories

What a publication depends on, by the kind of change that invalidates it, and what is retained across
it:

| Category | Changed by | Retained |
| --- | --- | --- |
| Content and semantics | Story bytes, setup Lua, the command manifest, libraries, the semantic index read by `\ref`, `\contents` and heading numbers | Authored lowering by story-body paragraph; each story's evaluated and captured result while its inputs are equal; itemization chunks per paragraph |
| Text metrics | Style chain, resolved composition, fonts | The story's shaping and line analyses, sharing what they keep; paragraph plans, composition, justification, expansion and protrusion per paragraph; none across a font change |
| Region and flow geometry | Frame chain, column boxes, the page box list | The last ready flow counts; a story's result while its own pages and frames stand |
| Paint and effects | Fill, stroke, opacity, clip, mask, transform | Per-page paint and packet units when keys match; effect pixels by exact key |
| Resources and fonts | Image and figure files, font identity | The decoded resource bank; image bytes in no story key |
| Page-dependent generated fields | What a repeated text asks of its page: its label, the last page's, the heading current there | A result for each set of answers, on every page that gives them |

A page is exact only when nothing on it reads a later page; `\page-count`, a reference to a later page,
endnotes, a balanced last frame, a moved note reference or a story placed by the page count read the
suffix. Publishing pages before the suffix is a deferred design ([ROADMAP](ROADMAP.md#proportionate-publication)).
