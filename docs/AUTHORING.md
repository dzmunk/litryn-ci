# One authoring language and document model

Litryn has one source language and one native composition model. Pages own physical
geometry and order, frames own regions and threads, and text has one owner: a
`\paginate`, whose text runs through as many generated pages as it needs, or a `\story`,
whose text runs through the frames that read it. There is no prose/publishing switch and no
source conversion.

"Template" in this project means only a starter source file copied at **New**; it
has no runtime construct.

## Three operations

Everything the language does with pages is one of three operations:

1. **Fixed publication.** `\page` and `\frame` place named regions exactly. Text
   beyond the last frame is overset, visibly, and is never discarded.
2. **Intrinsic pagination.** `\paginate` derives as many pages as its text needs, at its
   declaration position in page order. Nothing about those pages is written to source.
3. **Source-authoring assistance.** Checked planners insert, change or delete ordinary
   declarations for the editor's controls. They keep unrelated bytes and leave omitted
   defaults absent; what they write is exactly what a person could have typed.

## Five small documents

A plain report is one paginate. Nothing about its pages is written to source; its omitted
geometry is the language default:

```litryn
\style(basic,font-family:"Tinos",font-size:11pt)
\document(style:basic)

\paginate(report){
Quarterly report. Ordinary paragraphs continue onto new pages automatically.

A blank line separates paragraphs.
}
```

A one-page flyer uses an explicit page, story and frame:

```litryn
\story(notice,through:[block]){\strong{Open studio} on Saturday.}
\page(flyer,width:8.5in,height:11in){
  \frame(block,x:1in,y:1in,width:6.5in,height:3in)
}
```

A threaded article fills the frames its `through:` list names, in that order, and stops at the
last one; text beyond it is overset. Both frames have the same 6in measure (see
[Limits](#limits)):

```litryn
\page(opening,width:8in,height:10in){
  \frame(lead,x:1in,y:3in,width:6in,height:3in)
  \frame(rest,x:1in,y:6.5in,width:6in,height:2.5in)
}
\story(article,through:[lead,rest]){Long article text ...}
```

A fixed cover precedes an automatically growing body and a fixed back page. The paginate
sits between the two pages in page order (the bundled
[continuation example](../examples/continuation.litryn) is this document in full):

```litryn
\style(basic,font-family:"Tinos",font-size:11pt)
\document(style:basic)
\page(cover,width:6in,height:9in){
  \frame(title-frame,x:0.75in,y:3in,width:4.5in,height:2in)
}
\paginate(guide,decorations:[folios]){The guide's prose begins here and grows its own pages only.}
\page(back,width:6in,height:9in)
\story(title,through:[title-frame]){Field Guide}
\artwork(folios){\frame(folio,x:0.75in,y:8.4in,width:4.5in,height:0.3in){\page-number}}
```

Two paginates size independently: editing one changes only its own group's page count.

```litryn
\paginate(left-column){...}
\page(interlude,width:6in,height:9in)
\paginate(right-column){...}
```

## The root

The file root admits declarations, definitions, imports, setup, whitespace, comments and
the preamble: `document`, `style`, `let`, `command`, `use`, `font`, `page`, `paginate`,
`story`, `artwork` and one `\lua{...}`, each on its own line.
Placed objects are not root declarations: they live in [ordered bodies](#the-page-tree). `\command` declares a command, its signature read [as data](COMMANDS.md#declarations).

Everything else has no owner there and is refused where it stands: root text, a bare
`{...}` group, a registered or unregistered call, native vocabulary such as `\heading` or
`\blankline`, a second `\lua`, and a declaration placed in a line of text. The decision
comes from the grammar and the declared names alone, before any evaluation: a call is never
run to see whether it returns Content. The refusal names the location and says to put the
text in `\paginate{...}`, in the problem list, the SDK and on `litryn compile` stderr
(exit 3).

A refused document keeps its exact bytes and stays open, editable and saveable. Nothing
wraps it, assigns it to the first or only story, or migrates it, and no story is hidden.

**Empty source** is a well-formed document with no paginate, story, page or frame. Whitespace, comments,
a BOM or only `\document(...)` are the same, and opening one changes nothing. Output that
needs pages says so: `litryn compile` to PDF or SVG exits 8, the session's proof refuses,
preflight and facts report zero pages, and the editor shows an empty state offering New and
the source. A deliberately authored `\page` with nothing on it is one blank page, which is
different: it has a page to hold.

**A story alone places nothing.** A `\story` is text for frames. Until a frame reads it, it
stays valid authored content, reported *unplaced*: preflight blocks export (exit 7) and the
status and inspector show it. Deleting a story's last frame leaves its text in place and
unplaced, never redirected or deleted.

`main` and `body` mean nothing: they are identifiers like any other. Renaming a story or a
paginate and its references changes nothing else, and neither the first nor the only text has
special semantics.

**Anonymous Content** stays where a construct receives and owns it: heading and list bodies,
inline scopes, command arguments, captions, figure descriptions, furniture and generated
Content need no story of their own. Content an unused argument holds is never evaluated.

`\document(...)` holds document-wide defaults and creates nothing: its `style`, the page
settings every page producer inherits (`size`, `width`, `height`, `margin`, `bleed`, `columns`,
`gutter`, `numbering`, `first-page`, `decorations`), `binding`, `slug`, `paper`, `layers`,
`default-layer`, `non-printing`, the baseline grid, `cmyk-profile`, `reading-order` and the
document's identity (`title`, `author`, `description`, `keywords`).

Names are bounded ASCII identifiers (63 bytes) in separate namespaces for pages and
paginates, texts (stories and paginates), placed objects with their groups and regions, and
declarations; a paginate's id is in the first two. Declarations share one namespace
(LANGUAGE_12 §12 "Names"): a `\let` value, a named style, an artwork, a command and a `\use`
named alike are problem 3168 at the later one ([LANGUAGE](LANGUAGE.md#named-styles)). Forward references are allowed.
Declaration order defines page order (pages and paginates). Reading order is page order: a
paginate's text at its first page, a story at its first frame (frames on one page in source
order); `reading-order` moves the stories it lists to the front, and an unplaced story is not
read. Missing, duplicate, cyclic and malformed values refuse the
whole graph with a source-located diagnostic, never a partial layout.

## Shared styles and commands

A starter copies source once at New; a library is a live relationship. `\use(house, file: "styles/house.litryn")` makes `house.body`, `\house.note{...}` and `house.logo` available
in this document while each file keeps its own bytes and identity
([contract](LANGUAGE.md#project-local-libraries)). Library edits reach dependents on their next
prepare, as Dependencies makes visible in the editor. They are not document edits: they have no
revision, journal entry or Undo in the document.

Every part of a style is optional except its name, its subject. Its properties are its own flat
options, text, paragraph and composition alike ([LANGUAGE](LANGUAGE.md#named-styles)), and `base`
names what it inherits. Composition settings, including `composer: paragraph | line`, have one
cascade: `\block` (innermost first), then a paragraph style chain, then the document's style
(`\document(style: name)`) and its chain, then the default of paragraph.

## Paginate and page order

```litryn
\paginate(guide,size:a5,margin:(top:20mm,bottom:25mm),columns:2,gutter:0.25in,
  decorations:[folios]){
The guide's text.
}
```

The subject is the id, and it is optional: `\paginate{...}` is whole, and so is a `\page` without
one, alone, in a spread or in a paginate's text. An id names both the paginate and its text:
there is no separate story id. It is unique among pages and paginates and among stories. An
id-less paginate is `@paginateN` and an id-less page `@pageN` in the editor and the SDK, numbered
in source order among the id-less ones of their kind: a name no source can spell, so nothing can
name it, and the editor's requests to it carry their revision (a paginate written before it
renumbers it). Its text is the story `@@paginateN` (as an id-less frame's is `@@frameN`) and its
generated pages are `@@paginateN/k`. Pages lists it as Paginate N, and a page by its number. Edit
pages, Page numbering and Decorations write options to one with none in a new list,
`\paginate(width: 5in){…}`, and removing its last option removes the list: no edit writes an id
or `()`. The body is the text, Content and nothing else; it is required,
and `{}` is an empty text. Width and height default to 6in and 9in, each margin to 0.75in, the
gutter to zero, columns to one (at most 16), bleed to zero and decorations to none, so
`\paginate{...}` is complete. The text area of each generated page is the page minus
its margins, divided into equal columns. A paginate whose text area or column measure is not
positive is refused as geometry, before any layout.

- **Balanced columns.** `column-balance: true` (false when omitted) sets the columns of the last
  page to an even height, the least that holds the lines there ([LANGUAGE](LANGUAGE.md)); a
  `\frame` takes it too and balances when it holds its text's end. Pages Edit pages writes it with
  **Balance columns** and removes it when cleared; a frame's **Balance columns** goes with
  **Apply columns**.
- **Vertical alignment.** A `\frame`'s `vertical-align` (`top` when omitted, `center`, `bottom`,
  `justify`) places its composed text in its box after composition ([LANGUAGE](LANGUAGE.md#frame-alignment)):
  what each column holds does not change. The frame inspector's **Vertical align** writes it,
  `top` removing the option, one Undo step.
- **Auto-size.** A `\frame` that writes no `height` is as tall as its text, derived each time it
  composes and never written ([LANGUAGE](LANGUAGE.md#auto-size-frames)); `grow: up` keeps its `y`
  as its bottom edge. The frame inspector shows its **Height** read-only, a canvas resize changes
  its width alone, and **Fit frame to text** leaves it unchanged.
- **First baseline.** A `\frame`'s `first-baseline` (`ascent` when omitted, `cap-height`,
  `x-height`, `leading` or a length) sets how far below its top inset each column's first
  baseline stands, in composition. The frame inspector's **First baseline** writes it (Fixed
  with the length in points beside it), `ascent` removing the option, one Undo step.
- **Column rules.** `column-rule:` on a `\paginate` or a `\frame` is a
  [line](#drawn-shapes) (a paint, a `\let` line's name, or a record of `paint`, `width`, `dash`
  and `cap`, black and 1pt where not written; `none` draws nothing): a line down the middle of
  each gutter, from the top of the text area (a frame's inset box) to its bottom, on every page
  or frame with two columns or more, whatever text stands there, after the frame's own paint and
  before its text. The gutter's middle is the box's left plus k column widths and k - 1/2
  gutters, the column width taken once in layout units. A shaped frame or one on a path has no
  columns to rule. The frame inspector's **Column rule** writes `column-rule: name` with a
  colour's name in place of the line written there, one Undo step, and None removes it.
- **Paper.** `size:` names a paper: `a3`, `a4`, `a5`, `a6`, `b5`, `letter`, `legal` or
  `tabloid`, exact (a millimetre is 5/127 inch); or `width:` and `height:` give it directly, not
  both (problem 3051). A `\page` takes the same options. Pages Edit pages' **Paper size
  (named)** writes a paginate's `size:` (replaced or added, one Undo step), and None removes it so
  its pages take the document's paper; a paginate writing `width:` or `height:` refuses it, since
  which to keep is source's (as Width and Height under `size:` are the paper's).
- **Margins** are Insets: `margin: 20mm` sets every edge; `margin: (top: 20mm, bottom: 25mm)`
  sets the edges it names and keeps the rest (problem 3052 for an edge that is none or named
  twice; `inside` and `outside` wait for a binding). Pages Edit pages writes one edge into the
  record, adds the record when there is none, and turns a single length into the record of all
  four when one edge changes.
- **Document defaults.** `\document(size:, width:, height:, margin:, bleed:, columns:, gutter:,
  decorations:)` gives every page producer what it does not say itself (LANGUAGE_12 §4 rule 6,
  nearest wins): a margin record merges by edge, and decorations merge by key, so
  `\document(decorations: (first: [cover-band], rest: [folio]))` with
  `\paginate(notes, decorations: (rest: [notes-folio])){…}` keeps the document's first page. An
  inherited `first:` does not apply to a designed page. With a document paper, a designed page
  need not name its own.
- **The page box** (LANGUAGE_12 §7). `bleed:` is Insets like `margin:`, on `\document`,
  `\paginate` and `\page`, merged by edge nearest first, `inside` and `outside` resolved by the
  page's side. `\document(slug:)` is every page's slug, Insets too. Both are measured from the
  trim: on each edge the output's media reaches the farther of the two (PDF MediaBox and
  CropBox; BleedBox is the bleed, TrimBox the paper), so a slug smaller than the bleed adds
  nothing there. A frame past that reach warns (4003). `\document(paper:)` is the paper's
  colour: the editor's preview paints it under every page and the paint `paper` stands for it
  there, while output leaves the paper unprinted and `paper` prints as no ink. Pages Edit pages
  writes one bleed edge of a paginate as it writes a margin edge, and the document's paper (a
  colour's name) and slug (inches on every edge); an empty value removes either option.

A paginate occupies its declaration position in page order and expands there to its current
occurrences. A page's display number is its one-based position in the resolved order;
it is not an object identity. Generated pages and frames have the derived identity
`@id/N` (occurrence N of that paginate), distinct from page numbers, source spans and
publication-bound editing tokens. Decorations paint on generated pages exactly as on declared
pages, and their text stays read-only.

### Books

`\include("chapters/one.litryn")` at the root stands for that file's root declarations, in order
([LANGUAGE](LANGUAGE.md#books-included-files)): its paginates, pages, spreads and stories produce
pages where the `\include` stands, its styles and values join the document's, and page order,
numbering and references run on through it as if its text were written there. The model stays
one: one graph, one page sequence, one paint order; only Source differs, each file keeping its
own bytes and origins, so the main file's session edits the main file alone.

### Pages written inside a paginate

A `\page(...){...}` written inside a paginate's text is a designed page placed among that
paginate's pages (LANGUAGE_12 §4 rule 3): it follows the generated page on which its position in
the text falls, that page fills normally, and the text continues on the next generated page. It
may stand between paragraphs, sit inside a paragraph, which goes on after it, or sit in a
`\block` there; its place is the page holding the last line set before it, found line by line
when the paginate is sized. It takes the paginate's paper unless it gives its own `width` and
`height`, and the paginate's decorations unless it gives its own `decorations:` (`[]` for none;
§4 rule 6, nearest wins), and holds the full page tree, a frame with its own text included. It
moves with its paginate in page order and is not reordered on its own. In a story, a frame's
own text or an artwork, `\page` is no command of that text. A `\spread` written there is placed
the same way, all its pages together (see [Visual composition](#visual-composition), Spreads).

### A text's starting style

A text owner (`\paginate`, `\story`, a frame with its own text) takes no style or composition
of its own (LANGUAGE_12 §6). Text that starts in another style is wrapped in a block:
`\story(notes, through: [side]){\block(caption, composer: line){…}}`. The block holds
paragraphs, headings, lists and other blocks. The editor's story style and composer controls
rewrite this wrapper: choosing a style or composer adds one around all of the text, changes its
options, or removes it when it is left with none, in one Undo step; the text inside keeps its
bytes. An empty wrapper body and a `\blankline` inside it take the caret like an empty story.

### The paragraph box

A paragraph has a box (LANGUAGE_12 §6) with the names every box uses: `fill:`, `stroke:` (a
box's line, or a record of its [edges](#drawn-shapes): paragraph rules are its top and bottom
edges), `corner:`, `inset:` and `box-width:`; a `corner:`, `inset:` or edge record may be a
record named with `\let`, read exactly as if written in place. They are paragraph properties of a style (named or
`for:`) and options of a `\block`, whose own options come first, then its style and its bases,
then its `for:` styles, each property on its own. The box never inherits: `\format` refuses them
as its own options and draws no box for a style it applies, a document style's box applies to no
paragraph (the document style reaches text only by inheritance), and a `\block` with a box draws
it round every paragraph inside it, headings and lists included. A boxed block inside another boxed block
is not yet drawn: it is refused where the inner one is written.

```litryn
\style(callout, fill: paper-tone, stroke: (paint: rust, width: 0.75pt), corner: 3mm, inset: 3mm)
\style(ruled, stroke: (top: (paint: rust, width: 1.5pt)), inset: (top: 2mm))
\style(tag, fill: sand, box-width: text, inset: (left: 1mm, right: 1mm))
```

- `inset:` is one nonnegative length or a record of `top`, `right`, `bottom` and `left` merging
  with zero. The left and right insets narrow the paragraph's measure, so its lines break again,
  and the left one moves them in, whatever their direction (a list's marker hangs moved by the
  left one). The top inset is space above the first line of the box and the bottom inset space
  below its last line, inside the box: the `space-before` of its first paragraph and the
  `space-after` of its last stay outside it, and the spacing between paragraphs sharing it is
  inside. At the top of a column, frame or page, where the `space-before` is dropped, the top
  inset stays.
- `box-width:` is `column` (the default: the box spans its column), `text` (as far as the lines of
  its paragraphs reach, widened by its left and right insets, so a centred paragraph's box is
  centred too) or a positive length from the column's left edge (a short rule above a note; a
  right-to-left paragraph's is not yet measured from its right). It sets the box only, never
  where the lines break.
- Adjacent paragraphs whose boxes are the same box, every value equal however written, share one
  box: two callout paragraphs, or a block's paragraphs, are one box. A list's marker stands in its
  item's box.
- The box is painted behind its paragraphs' text, after its frame's own paint, in its frame's
  scope: fill, then stroke, as a frame's box is, with its corners. Each column, frame or page a box
  has lines in draws one part of it, from its first line's top to its last line's bottom there,
  widened by its top inset where the box starts and its bottom inset where it ends, and never
  beyond its column. Where a box breaks it is open: that edge is not drawn and its corners there
  are square, and a rounded box stroked by one line draws its stroke as the outline open there
  (aligned against the part it closes); a rule above a paragraph is drawn once, where it starts.
- A box stroked by edge may have rounded corners, its edges running along their arcs as a
  rectangle's do ([Drawn shapes](#drawn-shapes)); where a rounded box stroked by edge breaks, the
  edge there is left out and its corners there are square, so its other edges run on round the
  corners it closes. In a style, wrong values are the problems a frame's are (3070 corner, 3071
  edges, 3052 inset, 3072 box-width) located at what is wrong; as a `\block`'s own option the value is refused where it is written. A library's styles
  do not yet set the paragraph box.

Layout composes with the insets: a paragraph's plan is keyed by its narrowed measure and by its
left and right insets apart, so a changed inset composes it afresh and an unchanged one reuses
its plan, and the box's paint is derived again from the current source at every composition.

Edit style shows which box properties the chosen style sets. **Box fill**, **Box stroke**,
**Stroke width**, **Rule above** and **Rule below** with their widths, **Corner**, **Inset** and
**Box width** each write one option of the `\style`, one checked edit and one Undo step, as the
frame inspector's box controls do: an edge is changed as a frame's is (a stroke of one line
written out as its edges), **Inset** writes one length and 0 removes it, and **Box width**
Column removes it. A value reading a shared value is changed at its `\let`; a library's style is
edited in its own source. Pending: the box as a frame's object style, a boxed block inside a boxed
block, and the editor writing a `\block`'s own box options.

## Continuation

Each frame has one text owner (LANGUAGE_12 §4): its own text, or the one story whose required
`through:` list names it. A paginate's text fills its own generated pages and a story's text runs
through the frames its list names, in list order; the two never share text. A frame has no story
field. Text that fits one frame (a headline, a caption) is written in the frame itself,
`\frame(x: …, y: …, width: …, height: …){text}`: it is a story of its own and needs no id. With
one, `\frame(f, …){text}`, the story is named `@f`; without, the graph numbers the frame `@frameN`
and its story `@@frameN`, names no source can spell, so the frame has nothing
to rename: Rename refuses it as derived. A frame without
text of its own needs its id, since a story's list names it (problem 3047). The story is shown
where the editor shows stories, edited in place like any other, and deleted with its frame. It
takes no story options (its text uses the document's, or a `\block` inside it) and no list can
name its frame; story style, composer, thread order, Extend and Draw next frame refuse it. The
bundled [frame-text](../examples/frame-text.litryn) example writes a headline and a caption this
way. A story without `through:` (problem 3046), and a frame with no owner or with two (problem
3047), are located refusals, and a story set in frames never continues onto
generated pages. A frame named twice in one list is refused. `through: []` is an unplaced
story. A story in frames stops at its last frame; text beyond it
is overset, visibly, and is never discarded. Text never searches unrelated empty frames or
another text's pages, so different texts never compete for a destination.

The number of occurrences of paginate P is the larger of the occurrences that receive placed
lines of its text, and one. A paginate with no
text derives one editable page, whatever it is called and however the document was made.
Unused trailing occurrences disappear; growth and shrink happen inside P's group.

An empty text has one transient caret line in the first region it would flow through. The
line is not in source and paints nothing, so it is distinct from `\blankline`, an authored
empty paragraph with a marker; from `\newline`, a forced break in a paragraph; and from a
space. Typing on it inserts between the paginate's or story's braces, and Enter makes two
real empty paragraphs with the caret in the second. Deleting the last text, when
only whitespace remains between the braces, empties them again. An unplaced empty story
has no region, so it has no caret.

Composition obtains exact future regions from the paginate geometry. For each paginate, in
page order, the native producer composes its text once against the remaining page
capacity, records the occurrences actually used, and then composes the complete
publication against the resolved graph. The second composition is checked to use exactly
the resolved occurrences. Regions are consumed monotonically with the existing keep,
widow/orphan and break rules; no search repeats with one more guessed frame. Capacity has no
page, frame or story ceiling: sizing starts from the current occurrences and a quarter more and
grows while the paginate fills it and is still overset.

Each prepare reports one continuation outcome: `ready`; `unplaceable`, when a line fits no
region (for example a line taller than the text area of its pages) and leaves the remaining
text overset before capacity is reached; `limit`, when the paginate needs more pages than a
32-bit page number counts (there is no page ceiling: sizing doubles a paginate's capacity while
it fills it and is still overset, reusing the plans of the pass before); or
`search`, when sizing a text exhausted the bounded paragraph search, naming the paginate
and the exhausted kind. The sizing pass has its own allowance with the same four bounds
as composition (16,384 candidates, 65,536 states, 262,144 edges, 4,096 materializations).
Each of a paginate's growth passes composes its whole text, overset lines included, so each
starts from the allowance its text started with, and only the pass that settles is debited.
A text whose evaluation is refused stops sizing with the same document report as the
final composition. No outcome relaxes typography, shrinks text or drops content; source
and Save remain available.

Sizing tries the last ready occurrence counts first when plan reuse is on. That composition
is kept only when every line is placed with no spare occurrence, an exactness proof, not a
guess. Otherwise, when it implies other counts (a text that stopped short keeps the occurrences
it used; an overset one adds what its unplaced lines would fill at the rate of its placed ones),
the texts are composed once more at those, kept by the same proof alone. Failing that, the
compositions are discarded, reported as rejected, and the text is sized as above. Output equals
cold composition either way, and cache-off stays the cold route.

Notes do not change this. An endnote's body is set where `\endnotes` collects it, as ordinary
paragraphs of its own text after their labels, so the collected notes continue through columns,
frames and pages as any of that text does, and size the text as it does; a text's pages never
depend on its notes' marks. A footnote's place at the foot of the column holding its mark makes a
column's capacity depend on the text it holds: composition's state carries it (the height the
column's footnote area holds and the note lines still owed), not this sizing. The bodies are
entered after their text, each when its mark is met, composed once alone at the thread's narrowest
measure to learn their lines' heights and again in order, and placed after the text in footnote
areas that placement appends as columns of their own after the thread's, each at its column's
foot; placement checks the areas independently of composition (a note's first line in its mark's
column, an area holding its lines exactly, no owed line left out that would have fitted). A note
carried past the last column is overset and sizes the text as overset text does, so a paginate
gains pages of note lines.

## The page tree

Paint order and containment have one source representation: ordered bodies.

```litryn
\page(poster,width:6in,height:9in,decorations:[folios]){
  \group{
    \rectangle(x:1in,y:1in,width:4in,height:4in,fill:(r:228,g:236,b:244))
  }
  \frame(copy,x:1in,y:2in,width:4in,height:2in)
}
```

- **Sibling order is the only paint order.** Earlier siblings paint first, later ones over
  them, and a group paints its descendants contiguously at its position. Nothing else
  orders paint: not an identifier, a page position, reading order or thread order. Renaming
  an object does not restack it, and restacking one does not rethread a story.
- **A body holds** `\frame`, `\image`, [drawn shapes](#drawn-shapes) (declared outlines and
  booleans among them) and `\group{...}`. A body holds at most 15
  levels of group, with a leaf as the 16th. A document holds any number of nodes and bodies
  (ROADMAP D11).
- **A group, an image and a drawn shape have no id** (LANGUAGE_12 §3): `\group{…}`,
  `\group(x: 1in){…}`, `\image("images/river.png", x: 1in, y: 1in, width: 2in)` and
  `\rectangle(x: 1in, y: 1in, width: 2in, height: 1in, fill: rust)` are whole, and `id:` on any of
  them is an unknown option. Each is node N of its revision, `#N`, in the editor and the SDK; that
  number is never saved and changes when the tree does. Two of them are never one: an input, an
  `area:` or a shared value reaches exactly the object that reads it.
- **Containment is the only page ownership.** There is no parent, page or rank field that
  could contradict it, and each object has exactly one place.
- **A neutral group is only structure.** With no [composition property](#visual-composition) it
  is the identity: children keep their parent's coordinates, it paints nothing itself and its
  bounds are derived. An empty group paints nothing, places nothing and keeps no page alive.
- **Decorations paint first.** `decorations: [folios, band]` on a `\page` or `\paginate` paints
  each named artwork whole, in list order, before the page's own content: InDesign's parent-page
  items. On a paginate, `(first: […], rest: […])` chooses by page: `first` is its first page and
  `rest` every other; a designed page has only `rest`. A record that names another key is refused
  with a hint (problem 3045), and `[]` is none. A decoration's text repeats read-only on every page, a fresh copy
  each, so it may hold `\page-number`, `\page-count` and running heads
  (`\ref(\heading(level: 1), show: title)`, [LANGUAGE](LANGUAGE.md#links-and-references)),
  read after the text is laid out. Edit the artwork once and every page follows.

### Drawn shapes

`\rectangle`, `\ellipse`, `\line` and `\path` draw (LANGUAGE_12 §3, §5):

```litryn
\rectangle(x: 12mm, y: 60mm, width: 81mm, height: 36mm, fill: \tint(sand, amount: 50%), stroke: rust)
\ellipse(x: 62mm, y: 12mm, width: 26mm, height: 26mm, fill: sand)
\line(x: 12mm, y: 132mm, to: (x: 81mm, y: 0mm), stroke: (paint: sand, width: 0.5pt))
\path(x: 12mm, y: 140mm, stroke: (paint: sand, width: 1.5pt)){
  \to(x: 27mm, y: 0mm, via: (x: 13.5mm, y: -3mm)) \to(x: 54mm, y: 0mm, via: (x: 40.5mm, y: 3mm))
}
```

- **Geometry.** A rectangle or an ellipse takes `x`, `y`, `width` and `height`, the sizes required
  and positive, or `area:` instead ([below](#generated-pages)); the ellipse is inscribed in that
  box, four cubics from one fixed kappa, exact under translation. `x` and `y` default to 0, here
  and on every frame, image, path, artwork use and group (LANGUAGE_12_TASK amendment 17): an
  object that states neither stands at its parent's origin, and an editor move writes only the
  axes it changes, after the object's last option. A line runs from `x`, `y` to
  `to: (x:, y:)`, both parts required, a point in its own coordinates, whose origin is its `x` and
  `y` (LANGUAGE_12 §12), so `to: (x: 81mm, y: 0mm)` runs 81mm right; one that ends where it
  starts is refused. A missing length or `to:` is problem 3014. Every coordinate is signed.
- **Paths.** `\path(x:, y:, fill:, stroke:)` draws any outline from the segments of its body, in
  coordinates whose origin is its `x` and `y` (both default to zero). `\move(x:, y:)` starts an
  outline; the first starts at the origin without one. `\to(x:, y:)` draws a straight segment to
  its point, and `\to(x:, y:, via: (x:, y:))` a curve that passes through `via` halfway: the
  quadratic whose control point is 2 `via` − (start + end) / 2, computed exactly from the written
  lengths and materialized once. `\close` closes an outline back to its start. An outline may stay
  open: a fill closes it, a stroke does not (butt ends). The fill rule is non-zero. Problem 3066
  locates a body holding anything but segments, one that draws nothing, a `\move` not followed by
  a `\to`, a `\close` with nothing drawn to close or followed by anything but a `\move`, and a
  segment outside a `\path` (in a page or artwork body; at the file root it has no receiver, and in
  text it is an unknown command). Each coordinate is a signed absolute Length within 4096in of the
  origin, and a path holds at most 4,096 segments, its implicit first move included; past either,
  and for a `via` whose control point leaves that range, problem 3017. A path's bounds, for a
  group's fit, its gradient's box, its wrap and its selection, are the box of its end points and
  each curve's extremes as materialized (`litryn_path_bounds`): the curve's own extreme on each
  axis, where its derivative is zero, not its control point, which lies beyond `via`: a
  quadratic's (every `via` curve) exactly, rounded outward to the unit (2^-32in); a cubic's by
  integer halving, never inside the curve and at most three units outside it; exact where an end
  is the extreme, as for an ellipse's and a rounded corner's arcs. A shaped frame's box is those
  bounds; turning it back into a rectangle writes their size, and a size with no plain spelling
  (a curve's extreme rarely is a round length) is written rounded up to a hundredth of a
  millimetre, so the rectangle still holds the outline.
- **Paint.** `fill:` is a colour value, a tint, a gradient, which spans the shape's box, or `none`.
  Both default to none, except a line's stroke, which is the built-in black. A whole stroke's paint
  may be a gradient too, on a line, a drawn shape, a frame or a column rule (`stroke: (paint: dusk,
  width: 2pt)`), not yet on a paragraph's or a table's box:
  it spans the box its line paints ([QUANTITIES](QUANTITIES.md#shared-values), Gradients), and an arrowhead takes its line's. A box's edge and a `\let` line are lines of one
  colour, so a gradient there is problem 3061. A shape painting neither paints nothing; LANGUAGE_12 calls that a warning, which
  the engine has no channel for yet. `overprint: none | fill | stroke | both` (none) says which of
  its paints overprint in the PDF; a line's is none or stroke, an arrowhead its stroke's (problem
  3073 otherwise).
- **Lines.** `stroke:` is a line (LANGUAGE_12 §5): a paint, a `\let` line's name, or a line record
  of the parts its shape takes, merging by part with the default line: `paint`; `width`, a positive
  absolute Length, 1pt; `dash: [3pt, 2pt]`, one to eight positive absolute Lengths, on and off
  alternately from the outline's start (phase zero), an odd list repeated as PDF and SVG both
  repeat it (both outputs write it twice), and `[]` solid, the default; `cap: butt | round |
  square` (butt); `join: miter | round | bevel` (miter, limit 4 in PDF as in SVG); `align: inside |
  center | outside` (center); and `start` and `end`, arrowheads `none | arrow | triangle | circle |
  bar` (none). So `stroke: (width: 0.5pt)` on a line is thin and black. A rectangle, an ellipse and
  a boolean take paint, width, dash, cap, join and align; a path and a drawn outline take every part
  but `offset`; a line every part but `align` and `offset` (`offset` is a text line's). A part the
  shape does not take, an unknown or repeated part, and a wrong value are problem 3067, located at
  that part. A record's first part names a line part; a record of a colour's parts (`r`, `g`, `b`, `c`,
  `m`, `y`, `k`, `l`, `a`, `gray`, `spot`, `fallback`) is a colour. **Named lines**: `\let(hairline: (paint: ink, width: 0.25pt))` declares a
  line, recognised by its record's first part and checked part by part where it is declared; it is
  used by its name, `stroke: hairline`, standing for the whole line (a record cannot extend it), and
  where it is used it must write only parts that use takes. A line's name is no paint (`fill:
  hairline` is problem 3035) and no number.
  - **Alignment** is drawn exactly by clipping: an inside stroke is painted twice as wide, clipped to
    the outline (non-zero); an outside one twice as wide, clipped to the outline's outside (a
    rectangle around its extent widened by four widths, the outline taken out even-odd), and
    painted beneath the shape's fill. Even-odd equals non-zero wherever no part of the outline lies
    over another, which holds for rectangles, ellipses and booleans; where a path's outline does,
    its fill, painted over the stroke, covers it, so `align: outside` on a path needs a fill.
    `inside` and `outside` need every part of the outline closed. Either refusal is problem 3068.
  - **Arrowheads** are filled in the stroke's paint after it, sized from its width w: `arrow`, a
    barbed head with its notch on the end, its tip 3w beyond and its back corners w behind, 2w to
    each side; `triangle`, its base 4w across the end and its tip 4w beyond; `circle`, 4w across,
    centred on the end; `bar`, w thick and 4w long, centred across the end. Each covers the
    stroke's own end whatever its cap, and is never dashed. Its direction is the way the line goes
    on at that end, from the last point before it that differs (a curve's control point); the head
    is materialized once in integer arithmetic (the direction scaled into [2^29, 2^30), its length
    an integer square root, each offset rounded toward zero). A path's `start` is at its first
    outline's start and `end` at its last outline's end; on a closed end either is problem 3069.
  - The stroke paints over the fill (beneath it when aligned outside), centred on the outline, as
    one more paint record of the same shape.
- **Corners.** `corner:` rounds a rectangle (LANGUAGE_12 §5, §12): one length, zero or more, for
  every corner, `corner: 2mm`, or a record of the corners it names, `(top-left:, top-right:,
  bottom-right:, bottom-left:)`, each at most once and merging by part with zero (square), so
  `corner: (top-left: 4mm)` rounds one corner. The record may be named with `\let`,
  `\let(leaf: (top-left: 12mm, bottom-right: 12mm))` and `corner: leaf`, read exactly as if
  written in place, on a drawn rectangle, a frame, a paragraph's box and a table's, row's or
  cell's (a library's record, `house.leaf`, only on a drawn rectangle and a frame). A negative radius, a plain number, and an unknown,
  repeated or unnamed corner in a record are problem 3070, located at what is wrong; `em` and
  percentages refuse as in any geometry field, a name no `\let` declares as a number is an unknown
  value, and `corner:` on an ellipse, a line, a path or a boolean is an unknown option. Each radius
  is materialized once and limited to half the box's shorter side, the engine's rule (LANGUAGE_12
  sets none), so corners never overlap: an oversized radius draws a half-round end and the arcs
  stay circles. The outline starts at the top
  edge's start and runs clockwise: each straight edge that has a length, then each corner that has
  a radius as a quarter circle drawn by one cubic whose handles lie on its tangents at the radius
  times 4/3 tan(π/8) = 4(√2 − 1)/3 (in Q0.62, rounded once to the nearest unit), then a close; a
  rectangle with no radius left is the plain rectangle, byte for byte. Fills, gradients, strokes,
  dashes and alignment follow that outline; `corner:` is geometry, not paint, so an outline value
  takes it ([below](#geometry-values-and-clipping)). Its bounds stay its box.
- **Edges.** A rectangle drawn as itself (and a frame, [below](#a-frames-own-paint)) is a box,
  and its `stroke:` may be a record of its edges (LANGUAGE_12 §5, §12): `stroke: (top: ink,
  bottom: (paint: ink, width: 0.5pt))`, each of `top`, `right`, `bottom` and `left` at most once
  and each a line of a box's parts (paint, width, dash, cap, join and align), merging by part with
  the default line as a whole stroke does; an edge not written is not stroked, and one written
  `none` or as a record without a paint strokes nothing. A record whose first part names an edge is
  an edge record and one whose first part names a line part is a line; an edge record holding
  anything else (a line's part, an unknown name, an entry with no name), an edge written twice,
  and a line record holding an edge are problem 3071, located where the record leaves its first
  part's kind. An edge record goes with `corner:` as any stroke does (below). An edge record
  on an ellipse, a line, a path, a boolean or a drawn outline is no paint, refused as a colour
  (problem 3059) at the record, and in a geometry value `stroke:` is a paint option (problem
  3016). An edge record may be named with `\let`, `\let(rules: (top: hairline, bottom:
  hairline))` and `stroke: rules`, read exactly as if written in place (on every box that takes
  edges, as a corner record is); the inspector then changes no edge, since the record is the `\let`'s, refused as a
  relationship. The edges are drawn clockwise from the top in runs: neighbouring edges
  whose strokes paint alike (paint, width once materialized, dash, cap, join and alignment) form
  one run, drawn as one open outline from its first edge's start through the corners to its last
  edge's end, so its edges meet with its join and its dashes run on round the corners, and its two
  free ends take its cap; runs are painted in the order of their first edges, after the fill, and
  an edge different from its neighbour ends at the shared corner with its own cap (butt, so two
  centred edges of different lines leave the corner's outer square unpainted; `cap: square` or
  aligning both inside fills it). Four edges alike are the box stroked by that one line, painted
  exactly as `stroke:` with that line paints, record for record. Each edge runs along its own line:
  the box's edge, moved half the edge's width into the box for `align: inside` or out of it for
  `outside`, the exact sum rounded once (so an aligned edge is drawn at its own width, never
  clipped); where two edges of a run meet, the corner is where their lines cross. At a rounded
  corner (LANGUAGE_12 §5 names no rule; this is Litryn's) each edge's line runs on along the
  corner's arc, about the corner's centre, its radius the corner's less the line's shift into the
  box: a run turns the whole arc between its edges, and an edge different from its neighbour (or
  beside an edge not stroked) stops at the arc's middle, on the corner's diagonal, with its own
  cap, so two different edges meet there. Where the shift reaches the radius (an inside line
  wider than twice the radius) the arc is a point, and the line meets the diagonal instead, as a
  square corner's lines meet. Each arc is the corner's quarter circle as a rounded rectangle draws
  it, split at its middle by halving (each new point rounded down once), so two edges of one line
  meeting there make exactly the rounded rectangle's stroke; four edges alike are that stroke.
- **No id, no kind.** A drawn shape has no id: it is `#N` in the editor and the SDK. `id:`, `kind:`
  and `color:` are unknown options, and so are `fill:` and `area:` on a line.
- **Outlines drawn.** A [geometry value](#geometry-values-and-clipping) named with `\let` is drawn
  by writing its name as a command, with `\path`'s options and no body: `\leaf(x: 4mm, y: 12mm,
  fill: sand, stroke: rust)`, its outline's origin at `x`, `y` (default zero). `\union`,
  `\intersect` and `\subtract` are drawn the same way, their body the outlines they combine:
  `\subtract(x: 38mm, y: 12mm, fill: sand){\ellipse(width: 18mm, height: 18mm) \ellipse(x: 5mm,
  y: 5mm, width: 8mm, height: 8mm)}`. Their bounds, for a group's fit and a gradient's box, are the
  box of the result's points as materialized.
- **Editing.** The rectangle, ellipse and line tools draw `\rectangle(x:, y:, width:, height:,
  fill:)` and `\line(x:, y:, to: (x:, y:), stroke:)`; the shape inspector edits the geometry, a
  line's stroke width and the channels of the fill, or of a line's stroke, where they are written
  as a record, and its swatches write a named colour there (`fill: rust`), adding one where none is
  written (on a path or an outline with no option list, as a list of its own, `\path(fill:
  rust){…}`). Its stroke controls (width in points, dash solid, dashed `[3pt, 2pt]` or dotted
  `[1pt, 1pt]`, cap, join, align, start and end) each write one part into the written `stroke:`,
  one Undo step: replaced where written, added to a record, a bare paint becoming the record's
  paint, a line with none gaining `stroke: (width: 0.5pt)`; choosing a default removes the part,
  a record left with its paint alone becomes that paint, and a line's record left empty is removed.
  They are off for a shape that strokes nothing, for a part it does not take, and for a stroke
  written as a line's name, which is edited at its `\let`; an alignment or arrowhead its outline
  cannot draw refuses and changes nothing. A path or a drawn outline is selected, moved (its `x` and `y` only; resizing
  refuses), grouped, reparented and deleted like any shape and listed in Layers as `Path`, by its
  outline's name (`leaf`) or as `Union`, `Intersect` or `Subtract`; its segments and operands are
  edited in Source. A rectangle's or ellipse's **Stroke** gives or removes its whole stroke by a
  paint's name (a record's paint alone is replaced). **Duplicate** copies any drawn shape's whole
  declaration, its options and a path's segments or a boolean's shapes included, onto the next
  line a quarter inch on, moved as a move would move it; an arranged shape refuses. There is no
  pen tool. A rectangle's **Corner** (points) writes
  `corner: 4pt`, one radius replacing a record, and 0 removes it; a corner reading a shared value
  is changed there. A rectangle's **Edge**, **Edge stroke** and **Edge width** edit its stroke by
  edge, as a frame's do ([below](#a-frames-own-paint)); its stroke controls are off while its stroke
  is by edge.

### A frame's own paint

A frame has its own `fill:`, `stroke:` and `corner:` (LANGUAGE_12 §5), read exactly as a
rectangle's: `fill:` a paint, `stroke:` a box's line (paint, width, dash, cap, join and align; no
arrowheads) or a record of its [edges](#drawn-shapes), and `corner:` as above. A frame ruled
above and below its text is `stroke: (top: hairline, bottom: hairline)`. They are painted in the frame's box (`x`, `y`, `width`,
`height`, or the box `area:` gives it) in the frame's own coordinates, inside its own scope, so a
turned frame turns its paint: the fill, then the stroke (beneath the fill when aligned outside),
both before the frame's text, as InDesign paints a text frame's fill and stroke behind its text.
They take the frame's place in sibling order, so a shape after the frame paints over its paint and
its text alike. `inset:` keeps the text off the edge, unchanged; nothing of the paint reaches the
text: no property, no clip and no change of line breaks (a rounded corner does not shape the
text, which needs `shape:`, not yet available). A frame in an artwork takes them too, painted where
it stands among the artwork's leaves in the box each use resolves (its inputs, a decoration's
`area:`), its text over all of the artwork's leaves as before; a `\body` frame of a use without a
body still paints its box. Generated body frames of a paginate have none. A frame paints as one
more source after the page's shapes, and with no fill and no painted stroke it paints nothing.

```litryn
\frame(note, x: 12mm, y: 78mm, width: 81mm, height: 52mm, inset: 4mm, fill: paper-tone,
  stroke: (paint: rust, width: 1pt), corner: 3mm){A boxed note.}
```

The frame inspector's **Fill** and **Stroke** choose none, a built-in colour or one of the
document's colours or gradients; **Stroke width** (points) merges into the stroke as
the shape inspector's does and is off until the frame strokes, or when its stroke is a line's name;
**Corner** (points) writes one radius, 0 removing it. Each is one checked edit of the `\frame`, one
Undo step: added after its id, replaced where written, a record without a paint gaining it first,
and `None` removing the option; a value already so changes nothing, and a comment in what changes,
a line's name or a corner reading a shared value refuses. Paint written otherwise (a record, a
tint) shows as written and is edited in Source.

**Corners** chooses All or one corner. With All, **Corner** shows a one-length radius and is
empty, marked per corner, on a record, which a radius replaces. With one corner it shows that
corner's radius and changes it alone: a one-length corner becomes the record of its four
corners, the others' length copied as written (`corner: 4mm` with the top right made 0 becomes
`corner: (top-left: 4mm, bottom-right: 4mm, bottom-left: 4mm)`); a record's part is replaced,
added after its last part or, at 0, removed, the option with its last part. A corner reading a
shared value, or a record named with `\let`, refuses; a part reading one refuses only when it is
the part changed. The Styles box's Corner does the same on a style's paragraph box.

A fill, stroke or corner the frame or rectangle takes from its `style:` is
[no value of its own](LANGUAGE.md#named-styles), and the inspector says so (*From its style: …*). A change
there is written on the object, never on the style: its own option replaces the style's whole
value, records not merging, so the change is planned over the style's value as written and that
value with the change becomes the object's option, whitespace runs collapsed (the `boxed` stroke
`(paint: ink, width: 1pt)` with Stroke width 2 writes `stroke: (paint: ink, width: 2pt)` on the
frame); where the change would remove the value the object writes `none`, or `corner: 0pt`. Edit
style changes the style for every object that takes it.

**Edge** chooses top, right, bottom or left; **Edge stroke** (a colour or None) and **Edge width**
(points) show and change that edge, each one checked edit of the box's `stroke:`, one Undo step.
On an edge record the edge's own line changes as a whole stroke's does (its paint replaced, or
added first to its record; its width merged into it), None removes the edge, and the stroke with
its last edge, and a paint for an edge not written adds it after the others. On a stroke of one
line, changing an edge writes the line out as its four edges, each the line exactly as written and
the chosen one with the change spliced into its copy (`stroke: rust` with the bottom made black
becomes `stroke: (top: rust, right: rust, bottom: black, left: rust)`, which paints as before but
for that edge); on a box that strokes nothing a paint writes `stroke: (top: rust)`. An edge's
width needs it painted; an edge or a stroke written as a line's name is edited at its `\let`
(its edge controls are off), a width reading a shared value is changed there, and a comment
anywhere in the stroke refuses. While a stroke is by edge the whole-stroke controls are off;
Corner and the edges go together, an edge running along a rounded corner's arc. **Hide** in Layers
takes a frame's paint with its text, and Extend copies it to the frames it adds.

A paginate's pages hold its text and its decorations, and nothing authored besides: a
`\paginate` body is its text, not an ordered body. What repeats on its pages is a decoration;
a page of its own among them is a page written in its text.

### Generated pages

A paginate's decorations repeat on each of its pages, and its text fills the page minus its
margins, in its columns (LANGUAGE_12 §4):

```litryn
\artwork(wash){
  \rectangle(x:0in,y:0in,width:6in,height:1in,fill:(r:244,g:240,b:228))
}
\paginate(notes,decorations:[wash,folios]){Field notes ...

\page(plate){
  \image("images/map.png",x:1in,y:1in,width:2in)
}

More notes ...}
```

- **One text area a page.** Every page of a paginate sets its text in the page minus its
  margins, divided into its columns with its gutter. A page whose text area gives a column no
  positive measure refuses as geometry, located at the paginate, before composing anything. A
  line too tall for the text area refuses with the rest of the text reported, and never adds
  pages without end. Designs that vary by page are separate paginates or designed pages.
- **Paint order** on a generated page: its decorations, then its text.
- **Nothing is placed on a generated page.** No command pins an object to one; the editor's
  drawing tools work on designed pages, and Add page adds one, with no id, after the last
  declaration.
- A story-anchored figure, table, `\group` or bare `\image` stays owned by its place in the text
  (`anchor: above`, LANGUAGE_12 §5): it paints with its line, in its frame's position, at its
  `align` in the column, at the size written or its picture's natural size. One in its line (no `anchor`, or `anchor: inline`) is one
  box of its line's text: it paints where its cell starts, its bottom on the line's baseline. One
  at `anchor: top` or `bottom` (a figure with its caption, a `\group` or an image) paints at the top
  or foot of the column holding its anchor line, the line written after it, which it keeps with:
  the two go on to the next column together when they do not fit, leaving the column short
  (LANGUAGE "Anchored objects"). The plan carries every line's final place; pagination places the
  objects again from the text's own walk and checks each line against it. One at `anchor:
  outside` or `inside` is a margin note: its line takes no extent, as a list's marker, and it
  paints in its page's margin one gutter from its frame's columns, its top at its anchor line's,
  stacked below the notes before it there; it moves no text. One with `span:` stands across its
  frame's columns with its caption, as a spanning paragraph does, at its `align` in their width.

Manual pages inside a generated group are not supported.

## Visual composition

One ordered visual model serves fixed pages, generated pages, masks and figure artwork. Leaves
place and paint (LANGUAGE_12 §5); transform, mask and opacity are `\group`'s, so one object with an
effect is the single child of a group with it. Six operations have one meaning each, and nesting
alone never selects any of them:

| Operation | Spelling | Responsibility |
| --- | --- | --- |
| Group | `\group{...}` | Own an ordered run of visual children |
| Arrange | `arrange:`, `columns:`, `rows:`, `gap:` and `content-align:` on a `\group` | Place the children one after another in a row, a column or a grid |
| Fit | `width:`, `height:`, `fit:` and `content-align:` on a `\group` | Scale the children's bounds into the group's box and place them there |
| Transform | `x:`, `y:`, `rotation:`, `scale:`, `origin:` or `matrix:` on a `\group` | Map the group's local coordinates into its parent's |
| Clip | `clip:` on a `\group`: `bounds`, its box; a geometry call; a declared outline's name | Restrict painting by geometry; paints nothing itself |
| Boolean geometry | `\union{...}`, `\intersect{...}`, `\subtract{...}` | Combine outlines, drawn or as a value |
| Mask | `mask: art` or inline `mask: \group{...}` on a `\group` | Multiply the group by the painted alpha of that artwork |
| Opacity | `opacity:` on a `\group` | Composite the finished group at a constant alpha |

**Spreads** (LANGUAGE_12 §7): `\spread(arrange: row | column | free){…}` shows two or more pages
together (problem 3055 for fewer, or an arrangement that is none of these). Its `\page` children are
pages of their own, in page order; in a `free` spread each takes `x` and `y`, which no other page
may. The spread's other children are in spread coordinates, its origin the top-left of its first
page, and paint over every page they reach (a photograph across the spine): each page uses them
shifted by where it stands in the spread, after its own content. On a page they are the spread's,
listed in Layers and read-only there. A spread's pages bleed only on its outer edges: an edge a page
shares with another page of the spread (the spine of a row, the fold of a column, any stretch where
two pages of a free spread touch) has no bleed, so `area: bleed` and the PDF BleedBox stop there;
the slug is unchanged. With layers a spread paints layer by layer like a page: in each, the page's
decorations and own content, then the spread's children on that layer (`[@spread1/notes]` in
Layers), so a spread's band on a top layer paints over every page's own text.

A spread may stand at the root or in a paginate's text, also inside a paragraph or a `\block`; its
pages then take the paginate's paper and margins where they write none, and stand after the
generated page its position falls on, as a written page does (below). With a binding a spread
starts on a left page: at the root a blank page `@blankN` is inserted before it (warning 4005);
in text it waits for the next generated page that ends on a right page, and only when the text ends
on the wrong side is one blank page inserted (warning 4005 again), numbered as a document page.

The editor shows a spread's pages together at their places in the spread, a row side by side, a
column one under another, a free spread at each page's `x` and `y`, and Pages marks its first page
*spread* and the others *beside*.

**Binding and sides** (LANGUAGE_12 §7): `\document(binding: left | right | none, first-page: right
| left)`. With a binding every page has a side from its place in page order, page 1 on
`first-page` (right by default). A `margin:` record may then name `inside` and `outside` instead of
`left` and `right` (never both kinds in one record; without a binding they are problem 3052): the
inside edge is at the spine, a right page's left edge and a left page's right one, and a nearer
record's edge replaces the edge it maps to on that page. A paginate's generated pages take their
side's margins. `decorations:` may name `left:` and `right:` (problem 3045 without a binding);
for each page the most specific key wins, `first` > `left`/`right` > `rest` > the plain list.
`area: margins` and `area: bleed` follow the side: a decoration's box is its page's, side by side,
and a page's leaf takes its own page's; a group, one transform for every page it decorates or sits
on, may not take a box that depends on the side (problem 3053).

**Side breaks** (LANGUAGE_12 §4, §7): `break-before: left | right` starts the paragraph on the next
page of that side, so with a binding only (problem 3175 without one). When the next page is of
the other side, one blank page stands between: it belongs to the paginate, counts in page
numbering, and paints nothing, no decorations and no column rule; it is never source and the
editor lists it read-only. Every page a `page`, `left` or `right` break opens takes the
paginate's `first:` decorations, like its first page. A root `\spread` under a binding starts on
a left page: where it would fall on a right one, a blank page `@blankN` on its first page's paper
stands before it, with warning 4005 at the spread. Under a binding, sizing places a paginate's
written pages where its last pass found them and composes again until they settle, so that every
page's side, and so every side break, is that of the final page order.

**Colours** (LANGUAGE_12 §5): a drawn shape's `fill:` and `stroke:`, a box's paint and text's
`color:` take any colour value: an sRGB `(r:, g:, b:)` record, CMYK `(c:, m:, y:, k:)`, grey
`(gray: 40%)`, Lab `(l:, a:, b:)`, a spot ink `(spot: "Name", fallback: (c:, m:, y:, k:))`,
`black` (K100), `white` and `paper` (no ink), `registration` (every ink), a colour named with
`\let`, or `\tint(colour, amount: 40%)` ([QUANTITIES](QUANTITIES.md#shared-values)). A fill whose
colour is an sRGB record keeps channels the inspector edits; a named colour, grey or tint is
changed by its value, or replaced from the shape's swatches, which write the colour's name and
list spot inks by name too. **Use CMYK** writes the four shares typed beside it as the whole
fill (a line's stroke paint), and **Overprint** writes `overprint: none | fill | stroke | both`
(a line's none or stroke): which of a shape's paints print over what is under them in the PDF,
rather than knocking it out. Text in the built-in `black`, by default or by name, overprints its
fill, as InDesign's [Black] does; a K100 record, an sRGB black and a tint of black do not.
`\document(cmyk-profile: "press.icc")` names the CMYK colours' ICC profile, a project file
supplied as a font is (problems 3074 to 3076); Export's **Choose CMYK profile…** supplies one
and writes the option. With a profile, transparency (a `blend`, an `opacity`, a mask) blends in
CMYK in the PDF, so black text on a page that blends stays K100 alone; without one it blends in
RGB, as the screen does ([LIVE_PUBLISHING](LIVE_PUBLISHING.md#print-colour)). A fill may be a gradient, `\linear-gradient([...], angle: 90deg)` or
`\radial-gradient([...])`, named or in place, in one colour space
([QUANTITIES](QUANTITIES.md#shared-values)); named gradients are swatches too. The PDF paints
every colour in its own space and the screen shows its sRGB preview
([LIVE_PUBLISHING](LIVE_PUBLISHING.md#print-colour)). Text takes `overprint:` too, in a style or
`\format` ([LANGUAGE](LANGUAGE.md)): `fill` overprints any colour's glyphs, `none` knocks out even
the built-in black; Styles' **Overprint in print** writes it. Pending: a spot ink in
a library's styles or in Lua, removing the profile from the editor (a Source edit), and a
`sha256:` pin on the profile.

**Page numbering** (LANGUAGE_12 §7): every page counts, in page order, from 1, printed or not.
`numbering:` on `\document`, `\paginate` or `\page` is a style, `arabic`, `roman`, `upper-roman`,
`alpha`, `upper-alpha`, `symbols` (*, †, ‡, §, ‖, ¶, then doubled) or `none` (the page counts and
shows no number), or a format with text only before the number, `"A-{n}"`, `"{n:i}"` (`{n:I}`,
`{n:a}`, `{n:A}`, `{n:*}` name the other styles). A page's numbering is its own, else its
paginate's, else the document's, else arabic. `start:` on `\paginate` or `\page` sets the count at
its first page; without it the count goes on across producers. Letters and symbols repeat past
their alphabet as a PDF page label does (27 is `aa`). `\page-number` in a decoration prints its
page's label and `\page-count` the last page's, and every PDF carries the labels as
`/PageLabels` when any page is not numbered 1, 2, 3, ... Misuse is problem 3056. Pages → Page
numbering writes `numbering:` or `start:` on the chosen page's `\page` or paginate, one Undo step
each; removing a setting is a Source edit. In flowing text `\page-number` and `\page-count` settle
like page references ([LANGUAGE](LANGUAGE.md#numbering-logical-order-and-the-outline)).

**Document identity** (LANGUAGE_12 §7): `\document(title: "…", author: "…", description: "…",
keywords: ["…", …])` says what the document is. It places nothing; each field is text (keywords a
list of text) and is written into every exported PDF: Info `/Title`, `/Author`, `/Subject` and
`/Keywords` (joined with `, `), with `/DisplayDocTitle` so a reader shows the title. Export →
Document identity shows and writes the four fields, one Undo step for each changed field; keywords
are typed `river, survey` and written as a list.

**Document layers** (LANGUAGE_12 §7): `\document(layers: [background, text, notes],
default-layer: text)` names paint layers bottom first; with layers the default is required. Any
top-level child of a page or artwork may take `layer:`, naming one of them (a nested `layer:`, an
undeclared name or a missing default is problem 3054), and a page's children follow the declared
order, content without `layer:` counting as the default where it stands. Each page then paints layer
by layer: in each, its decorations, then its own content or its paginate's text, which is in the
default layer unless `\paginate(layer: …)` says otherwise. A decoration paints in its artwork's
layers, which its top-level children name: an artwork whose children are on several layers paints
each child in its own layer, one row per layer it reaches (`[mix/background]`, `[mix/notes]`), and
its children's order must follow the declared order as a page's does. A use of an artwork
(`\name(layer: …)`) is one top-level child of its page and paints whole in its own layer. Layers
names each top-level row's layer. Document layers in Layers lists each layer with how many
top-level objects are on it and on which pages; **Hide** and **Lock** there hide or lock every
page's objects on that layer at once, as workspace state, writing no source (a paginate's text is
its own row, hidden or locked by itself). `non-printing: [notes]` names layers
that do not print; see [Non-printing layers](#non-printing-layers).

**`area:` places a leaf by a box of its page** (LANGUAGE_12 §5): `area: page` is the trim,
`area: bleed` the trim grown by the page's bleed on every side, `area: margins` the trim less its
margins. A frame, a rectangle or an ellipse takes it instead of `x`, `y`, `width` and `height`
(giving both is problem 3053), in its parent's coordinates. In a decoration's artwork each page the
decoration is on gives the box, so `\artwork(wash){\rectangle(area: bleed, fill: …)}` fills every
page it decorates, whatever its paper; a page written in a paginate's text on other paper than
the paginate's places those decorations by its own boxes. An artwork used by name or a drawn
outline takes no `area:`, and on a line or an image it is an unknown option: an image is fitted
to a box by a group. A top-level group takes `area:` as its position and size (`\group(area:
bleed, clip: bounds){…}` clips to the bleed; `fit` fits its children into that box); in an
artwork the group's box must be one for every page the artwork decorates, and a nested group,
a group that also gives `x`, `y`, `width` or `height`, or `area: bleed` where an inside or
outside bleed decides the edges by side is refused (3053). Such a leaf's place
is its page's: Layers and the canvas do not move or resize it, and say so.

```litryn
\let(lens: \ellipse(width: 3in, height: 3in))
\artwork(fade){\image("images/alpha.png", x: 0in, y: 0in, width: 3in)}

\page(plate, width: 6in, height: 9in){
  \group(x: 1.5in, y: 2in, width: 3in, height: 3in, fit: cover, rotation: -15deg,
         origin: (x: 1.5in, y: 1.5in), clip: lens, mask: fade, opacity: 80%){
    \image("images/river.png", x: 0in, y: 0in)
    \rectangle(x: 0in, y: 2in, width: 3in, height: 1in, fill: (r: 20, g: 40, b: 60))
  }
}
```

### Coordinates

- **Page coordinates** have their origin at the trim's top-left, inches down and right.
- **Local coordinates.** Every child uses its parent's coordinates. A page body and a neutral
  group use page coordinates, so nothing about a document without transforms changes.
- **Transform.** A leaf places and paints with its own `x` and `y` (LANGUAGE_12 §5); everything
  else is a group's. For a group, `parent = T(x, y) * T(origin) * R(rotation) * K(skew) *
  S(scale) * T(-origin) * local`. `x` and `y` are absolute Lengths, default zero. `rotation` is an angle in
  degrees (`30deg`, or a plain number), counter-clockwise as in InDesign, from -360 to 360, default
  zero. `scale` is a Ratio or a
  record `(x:, y:)` of them, of magnitude 1% to 10000%, default 100%; a negative one reflects across
  that axis through the origin, and zero is singular, so it refuses. `origin` is a record of local
  absolute Lengths, default `(x: 0in, y: 0in)`. The origin is authored: it never follows a selection
  or derived bounds, and a GUI gesture writes the origin it used. `skew` is an Angle below 90deg
  in magnitude (a plain number is the wrong kind), the horizontal shear as InDesign's shear
  angle: the vertical axis turned counter-clockwise, so on the y-down page
  `K = (1 -tan(skew); 0 1)` and a positive skew leans the group's verticals right, as italic does;
  or a record `(x:, y:)` of Angles whose `y` turns the horizontal axis counter-clockwise too,
  `K = (1 -tan(x); -tan(y) 1)`. Each tangent is taken once from the exact sine and cosine, Q31.32;
  no skew is exactly `R * S`. Layers' **Skew (degrees)** writes one Angle, x's (`skew: -15deg`),
  in place of what is written (empty when the group is chosen: the skew is read in Source).
- **Matrix.** `matrix: [a, b, c, d, e, f]` states the whole map instead of the named
  operations, with `parent = (a c e; b d f; 0 0 1) * local`: `a` to `d` Scalars of magnitude up to
  10000, `e` and `f` absolute Lengths. It stands alone: alongside any named operation it refuses,
  and a matrix with no inverse refuses. Authors rarely write it. Reparenting writes one when the
  object's new parent differs from its old by more than a translation, the only form that can hold
  the shear of a rotation under a nonuniform scale, so its appearance is kept to within 2^-20 of an
  inch per coefficient. A target that cannot keep it refuses.
- **Arrange** (LANGUAGE_12 §5), first in processing order. `arrange: row`, `column` or `grid`
  places each direct child that occupies anything (its bounds as a fit reads them, below) in the
  next cell, row by row, of a grid from (0, 0) in the group's coordinates: one row, one column, or
  `columns: n` wide (`rows: n` high instead, as many columns as that needs), n a whole number from
  1 to 65535. A column is as wide as its widest child and a row as tall as its tallest, `gap:` (a
  nonnegative absolute Length, zero by default) between columns and between rows; a child stands
  in its cell by `content-align`, `center` by default, so a row's children are centred down it.
  A child's own `x` and `y` only say where its bounds start, which the arrangement cancels: it is
  moved by `T(cell start + (cell - extent) * share - bounds start)` in the group's coordinates,
  outside its own map, exactly, and materialized once. Its children may therefore leave `x` and
  `y` out (a drawn shape; a frame still writes them). An arranged child does not move alone: a
  drag or a Layers move of it refuses, as an edit of its `x` or `y` does. An `arrange` that is
  none of the three, a count on a row or a column, both counts, a grid with neither, a count that
  is no whole number from 1, and `gap` without `arrange` are problem 3185, located at what is
  wrong; a child without exact bounds is problem 3063 as under a fit. An arranged group with a box
  and `fit` fits the arrangement.
- **Box and fit** (LANGUAGE_12 §5). `width` and `height`, positive absolute Lengths, both or
  neither (problem 3062), give a group a box: the rectangle from (0, 0) to (width, height) in its
  own coordinates, which its `x` and `y` then place. A box alone changes nothing. `fit:` scales the
  children into it: their bounds, the union of each child's axis-aligned box in the group's
  coordinates (a frame's, rectangle's, ellipse's or image's own rectangle, a line's two ends, a
  path's or a drawn outline's points,
  a nested group's children through its own fit and transform; never ink or a clip), are mapped by
  `children = T(align share of the free space - scale * bounds start) * S(scale)`. `contain` takes
  the smaller of width/bounds width and height/bounds height on both axes, `cover` the larger,
  `stretch` each axis its own. `content-align`, one of `top-left`, `top`, `top-right`, `left`,
  `center` (default), `right`, `bottom-left`, `bottom` and `bottom-right`, places the scaled
  bounds in the box: the free space before them is 0, one half or all of it. Fitting never clips
  and never recomposes text: a frame under fit composes in its own rectangle and paints scaled.
  The scale may be any size `Q31.32` holds, not `scale:`'s 1% to 10000%; beyond that the group
  refuses. `fit` without a box, `content-align` without `fit` or `arrange`, and `clip: bounds` without a box
  are problem 3062; an empty fitted group, bounds with no area, a use of an artwork, an `area:`
  leaf or a leaf whose geometry is an artwork input under a fit are
  problem 3063, located at what lacks exact bounds. The fit is exact rational arithmetic,
  materialized once to Q31.32 as a scale is; bounds reached through a turned or scaled nested
  group are its materialized corners, exactly.
- **Clip geometry and mask artwork** use the coordinates of the group after fitting and before its
  transform: its box's coordinates, so `clip: bounds` is exactly the box and turns with the group.
  Without a fit those are its children's coordinates.
- **Source-image coordinates** have their origin at the top-left pixel. They enter only through
  the file's natural size: placement scales the whole image, and a crop is its group's clip.
- **Shared values.** Any coordinate or size can read a [shared value](QUANTITIES.md#shared-values) or
  arithmetic over them, resolved exactly before layout.
- **Relative units.** Geometry has no containing measure, so Ratio and em values refuse
  in coordinates, with the missing context named. `opacity` and `scale` are the
  Ratios with stated bases in the [value matrix](VALUE_MATRIX.md).
- **Negative coordinates.** Drawn shapes and images may start at negative `x` and `y`, off the page or
  behind a clip. A frame's `x` and `y` stay nonnegative in its parent's coordinates.
- **Numbers.** Lengths stay exact until the native boundary. Each group's matrix is materialized
  once, ties-even, to Q31.32 coefficients; sine and cosine come from a fixed integer series, so
  every host computes the same bits. Output carries each group's own matrix, so no accumulated
  rounding reaches paint. Accumulated matrices (hit testing, handles, bounds) compose by the same
  integer arithmetic.

### Processing order

For one object, from the inside out; a leaf's only child is its own content:

1. Paint the children in order, in local coordinates, each moved to its cell when the group
   arranges them. An image paints its file's own samples through its placement. A fitted group
   maps them into its box.
2. Coverage is the product: child alpha, times `clip` coverage, times `mask` alpha. Opacity is
   one more factor over the finished children (step 4), so it never reaches a child separately:
   two overlapping shapes at `opacity: 50%` do not show each other through.
3. Map that layer through the transform. Its `shadow` and `glow`, drawn from that layer's
   coverage, go beneath it (shadow, then glow, then the layer), and its `feather` masks the layer
   itself.
4. Composite the three into the parent at the group's `opacity`, with its `blend` mode:
   source-over unless it says otherwise.

The order is fixed. Nesting two groups gives any other order and has the obvious result, because
a group's output is the input of its parent. Colors are sRGB-encoded with straight alpha. Blending
happens in the output's device RGB space, without gamma correction, in both SVG and PDF.

`blend:` names one of the sixteen modes PDF and CSS define alike (Compositing and Blending Level 1,
ISO 32000-1 11.3.5): `normal`, `multiply`, `screen`, `overlay`, `darken`, `lighten`,
`color-dodge`, `color-burn`, `hard-light`, `soft-light`, `difference`, `exclusion`, `hue`,
`saturation`, `color` and `luminosity`; any other value is problem 3095 at it. A blended group
composites into what lies beneath it up to the nearest isolated group: a group with a mask, an
opacity below 100%, a blend or a clip, or the page. SVG writes `style="mix-blend-mode:…"` on the
group's `<g>` (and isolates a clipped group, as SVG does); PDF draws the group as a transparency group
through a graphics state with `/BM`, makes the nearest clipped group between it and the next
transparency group a transparency group too, so the two isolate alike, and gives a page that blends
a page group in DeviceRGB with the white paper SVG paints, so blending over an empty page sees white
in every reader. Normal blends nothing. A group's blend is set in source or from the Layers panel's
**Blend**; a group in text (an anchored object) takes none yet, and blending CMYK or spot paint
happens in RGB as well.

`shadow:` and `glow:` (LANGUAGE_12 §5) each take a paint, `shadow: black`, or a record merged by
part over the defaults: a shadow `(paint: black, offset: (x: 1mm, y: 1mm), blur: 1mm, opacity:
75%)`, a glow `(paint: white, blur: 2mm, opacity: 75%)`, which has no offset. The paint is any
colour: RGB, grey, the built-in `black`, `white` or `paper`, CMYK, Lab or a spot colour, as its ink.
A blurred one in an RGB or grey colour (or a built-in, as its sRGB) is an image of that colour; one
in another ink is a mask of the same pixels (alpha) over a rectangle filled with the ink, so the PDF
prints the ink through an alpha soft mask of the effect and SVG shows the ink's preview through it,
the pixels the preview colour's own effect has. At `blur: 0` the hard copies paint the ink (the PDF
prints it, SVG shows its preview, as any fill). A blurred shade's paint may also be a gradient,
named or in place: it fills that rectangle, the effect's pixels' box (the grid planned for its
content and blur, in page space, or in the parent's coordinates when the parent at most moves),
through the mask of the pixels, so its angle and stops span that box as a fill's span its shape's,
an axial or radial shading in the PDF and an SVG gradient; the pixels are those its first stop's
colour gives. A hard one has no pixels for a gradient to span: its paint is a colour (problem 3129
at the paint). The blur is a length, zero or positive (a negative one, or
a positive one below 2^-32 inch, is problem 3130). Effects come after the transform, so a
shadow's offset is in page space whatever the group's rotation. Each is computed once by the engine, in core and in integer
arithmetic, so the preview, the SVG and the PDF hold the same pixels: the group's coverage sampled 4
by 4 per pixel (non-zero or even-odd per outline, nested clips and opacities composited
source-over), blurred by three box passes per axis approximating a Gaussian of standard deviation
`blur / 2`, then given the paint at the blurred alpha times `opacity`. A pixel is `blur / 4` on a
1/1200 inch grid, from 1/300 to 1/36 inch. The image is a PNG in SVG and RGB samples with a grey
soft mask in PDF (`/Interpolate true`), its alpha the PNG's byte for byte, placed in the group's
parent's coordinates. A shadow or glow covers filled and stroked rectangles, ellipses and paths,
lines with their arrowheads, boxes stroked by edge, images (a JPEG, or a PNG, one that can be
transparent by its alpha), the text of frames in the group with the figures and objects set in
it, and groups of them, exactly; anything else inside the group is problem 3131 at the option (a
use of an artwork, a mask, a nested shadow or glow, a placed PDF page or SVG, and under `blur: 0` a
PNG or TIFF that can be transparent, whose alpha is no outline to copy). A stroke through a map that skews
its pen or scales it unevenly is the item's own stroke mapped, as PDF and SVG stroke it: the raster
strokes it round in pen space (its own coordinates times s = sqrt(a² + b² + c² + d²)) and maps each
piece by the map over s, so a round cap or join becomes the pen's ellipse.

A frame's text covers by its glyphs' outlines and its underline, strike and overline rules, set
where the writers paint them: each line after every record that precedes it, so inside the group's
scopes at their clips and opacities. A glyph's outline is the one the shaping provider draws in
design units, each coordinate (a binary32 number) read from its bits as the nearest multiple of
2^-32, ties away from zero (exact from 2^-9 up), filled non-zero through the map that sets it:
`size / upem` each way, along x also its horizontal scale, y turned down, a turned glyph's axes,
then its origin, each entry of that map rounded half away from zero to 2^-32. So a glyph covers
the same pixels on every host. A rule is the rectangle the writers fill. The graph knows a frame,
not where its glyphs reach (an accent, a protruding or overhanging letter, text on a path), so
paint bounds the effect: the graph's bounds widened to every point of what the group paints and
five widths around a stroke, a 1200th of an inch wider; the size limit (problem 3133, also for more
than 2^20 outline edges) is then refused by paint, located at the option as the graph's own
refusals are.

A figure or an object set in that text (an image, a sized group, an artwork used in it) is painted
inside the group before its effects are computed, where it paints without them: among the group's
records after every record that precedes its line, so in the scopes its line paints in. Its
records are then the group's content like any other, read by the raster and copied by a hard
shade, and vetted as the graph vets the group's own content: a mask in it, an effect of its own
(effects do not nest), a placed PDF page or SVG, and under `blur: 0` a PNG or TIFF that can be
transparent are problem 3131 at the option, refused by paint, the one
step that sees them.

A PNG that can be transparent (its header has an alpha channel or a tRNS chunk), or a TIFF with
alpha that is somewhere not opaque, covers by its alpha, the decoded samples the PDF's soft mask holds: inside the window that shows of it, a sample
takes the alpha of the image pixel whose cell holds its point (the sample's centre in Q31.32 inches,
floored, mapped back by the inverse of the image's map, then column floor((x − left) × pixel width
/ box width) and row likewise), as a / 255 of a sample, composited source-over. An opaque image
covers its window whole.

A stroke's coverage is taken in the raster's own space at its width mapped there, as the writers
stroke it: each subpath of the outline as painted, its curves flattened as fills are, is the union
of a rectangle along each straight piece (half the width to each side), on the outer side of each
corner a bevel triangle, the miter (while 1 / cos(turn / 2) is at most the miter limit, 4) or a
disc, and at each open end nothing, a half-width square or a disc, all filled non-zero; a closed
subpath joins where it closes. Dashes cut each subpath by length from its start (a closed one is
open there), each dash with its caps. An aligned stroke is drawn twice as wide, clipped to its
outline (inside) or to the room around it without it (outside), as the writers clip it. Offsets
are exact integers (normals at 2^30, rounded half away from zero to 1/65536 inch); the bounds widen
by five widths for what a stroke paints beyond its outline.

Where the effect is drawn: a group in a page's body inside groups that at most move it has one
raster in its parent's coordinates, bounded by the graph. Any other is drawn once for each place
it paints, in page space: in an artwork (each use, a decoration on each page, a spread's own art),
on a page a flow writes, or inside a rotated, scaled, skewed or fitted group. Paint takes the map
from the group's parent to the page (the product of the scopes open around it), draws the content
through it, bounds the pixels by where that content paints there, places the image in page space
through a scope with that map's inverse, and moves a hard shade by its offset taken back through
the inverse's linear part, so offsets, blurs and pixels are in page space whatever the group's
parents do, and two uses at different angles have pixels of their own (the effect cache keys hold
every map). The graph cannot know each use's pixels (a use's transform and inputs give it its own
geometry), so their limits are paint's, located at the option. A group in a mask's body is drawn
in the coordinates the mask paints in, those of the scope it masks (after that group's transform,
before its fit): the scopes open around the mask's definition, then the masked group's own map.
Its image stands inside the mask's definition, so its alpha is part of the mask's alpha, as every
other record of the body is. A group in an artwork set in text as a figure or an anchored object
is drawn where the object stands: its records are painted after the stream's scopes around its
line have closed, so paint takes the scopes open where its records will stand once sorted into
place (every record of its page that precedes its line), and their product, then the object's
own scopes, is its map. Problem 3132 remains for a place with no map to the page, which the graph
refuses before paint, and for text set inside a mask's body; a group written in text takes none.
An effect has at most 4 million pixels
(65536 on a side), and a page's effects 16 million (problem 3133). The object does not knock out its shadow;
bounds, hit regions and wrap ignore effects. A group's shadow and glow are set in source or from
the Layers panel's **Shadow** and **Glow**, a part at a time.

`blur: 0` is a hard shadow or glow, drawn as vector and exact, with no pixels: an outer scope holding
a scope moved by the shadow's offset at its opacity, which holds the group's content again as
painted (its own scope with transform and clip, nested scopes with their clips and opacities), each
fill in the shadow's paint, each opaque image as the rectangle of what shows of it, and each blend
dropped, since a blend changes colour and never alpha. A frame's text is copied as the raster reads
it: each glyph's outline through the map that sets it (the same outline, read from the same bits,
and the same map) filled non-zero, and each underline, strike or overline rule's rectangle, one
filled path each, placed among the copies after every record that precedes its line, so in the
same scopes as the letters. The copy is shapes, not text: no glyph or font is written again, so a
reader extracting or searching the PDF finds the text once. One flat colour composited source-over
through the same scopes is the content's coverage, so a hard shadow is what the raster draws
before its blur. It takes the same content and places as a blurred one, except a PNG or TIFF that
can be transparent (problem 3131); its pixels count toward no limit. Each painting copy takes a paint source no object owns, as a blurred effect's image does.

`feather:` is a positive length (problem 3130 otherwise): the group is drawn through a soft mask
made from the same coverage, blurred as a blur of that length blurs it, each alpha `a` made
`max(0, 2a − 1)`, so the group is opaque well inside and fades to nothing at its edge. It takes the
same content and places as a shadow (3131, 3132, 3133). In SVG the mask is a `<mask>` holding the
engine's PNG, named by a third `<g>` between the effects and the group's own; in PDF an alpha soft
mask over that image. The Layers panel's **Feather (mm)** sets it.

An editing session keeps each effect's pixels across publications, keyed by everything that makes
them (the content as painted, the grid, the paint and the opacity, compared byte for byte), so a
publication whose effects did not change rasterizes nothing; without plan reuse every effect is
computed again, and publication reuse `verify` computes kept ones again and refuses a difference.

In SVG a group with an effect is one `<g>` with `transform`, `clip-path`, `mask` or `opacity`; a
fitted group's children are in a second `<g>` inside it whose `transform` is the fit. A group with a
shadow or a glow is two: an outer `<g>` with its opacity and blend, holding the effects' images and
then the inner `<g>` with the rest. An effect drawn in page space has its image in a `<g>` of its
own whose `transform` takes the page back to the group's parent; one in CMYK, Lab or a spot is a
`<mask>` holding its image, then a `<g>` through that mask holding one rectangle of the ink (in PDF a
transparency group with no colour space of its own, so the ink is not converted). In PDF a transform and a clip are graphics state, `q cm W n`,
and only a mask or an opacity below 100% makes a transparency group: a Form XObject with
`/Group << /S /Transparency /I true >>` and an ExtGState. Nothing is rasterized except a shadow's,
a glow's and a feather's blurred alpha, computed in core as above. A page holds at most 64 masks, refused in
every output; PDF forms nest at most 64 deep, refused at PDF export only, so an SVG of that
page can succeed where its PDF refuses.

### Geometry values and clipping

```litryn
\let(window: \rectangle(x: 1in, y: 1in, width: 2in, height: 2in),
  blob: \path{\to(x: 2in, y: 0in) \to(x: 2in, y: 2in, via: (x: 2.75in, y: 1in)) \close},
  ring: \subtract{
    \ellipse(width: 3in, height: 3in)
    \ellipse(x: 1in, y: 1in, width: 1in, height: 1in)
  },
  badge: \union{\window \ring(x: 2in)})
```

A geometry call written where a value is expected is an outline (LANGUAGE_12 §5): `\rectangle`
and `\ellipse` with `width` and `height` (positive and required; a rectangle also takes
[`corner:`](#drawn-shapes), its outline rounded), `\path` with its segments, and
`\union`, `\intersect` and `\subtract` of other outlines. It paints nothing and places nothing,
and an unused one is valid. Its options are its geometry only: `x` and `y` (default zero) offset
it in its own coordinates, exactly; `fill:`, `stroke:`, `layer:` and `area:` belong where it is
drawn, and written in an outline are problem 3016, located at the option. `\let(lens: …)` names
one; [written as a command](#drawn-shapes), `\lens(x:, y:, fill:)`, the name draws it. An outline's
name is no built-in command's (problem 3048) and shares the one namespace of declarations, so no
artwork has it; where a number belongs it is a value of the wrong kind (problem 3035). A
library's outline is used by its qualified name wherever a document's is, `\house.lens(x: 5mm,
fill: sand)`, `\union{\house.lens …}`, `clip: house.lens`, `shape:` and `along:`, as the geometry
the library resolved; it is the library's to rename or convert to a path (the editor refuses both,
"edit its source").

- **Clip.** `clip:` on a group takes `bounds`, its box; a geometry call, `clip: \ellipse(width:
  2in, height: 2in)`; or a declared outline's name, written bare, `clip: lens`. The geometry is in
  the group's coordinates after fitting. A record is no geometry (problem 3015); an unknown name
  refuses at it. `clip: outline` is the children's combined outline: each child's area as it is
  drawn (a shape's, a path's or a boolean's outline, a frame's, an image's or a rectangle's box,
  never a stroke), through its own map and any arrangement and the group's fit, in those same
  coordinates. One child gives its outline exactly; more give their union on the boolean grid, as
  `\union` makes it. A line has no area, so it adds nothing and paints only where it crosses
  another child; a stroke shows inside its outline only. A group with no child of any area, a use
  of an artwork or text inside (whose outline the graph does not hold), a group inside with a clip
  of its own, or an outline past the shape limits is problem 3186, located at the `outline` or
  what is inside.
- **Boolean geometry.** `\union{…}`, `\intersect{…}` and `\subtract{…}` combine at least two
  outlines, each a geometry call or a declared outline's name written as a command, `\ring(x:
  2in)`, its `x` and `y` offsetting it; `\subtract` is the first minus all the others. Fewer than
  two, anything else in the body, or a declared outline written as a call in a clip, is problem
  3015. Operands keep their source; the result is derived on every build, and is a real outline
  wherever one is admitted. An empty result paints nothing and clips everything.
- **Fill rule.** Every outline fills non-zero: a hole is made with `\subtract`.
- **Numerics.** Operands flatten with chords within 1/4096in, then snap to a grid of 1/65536in,
  inside plus or minus 4096in. Intersections and winding are integer arithmetic, so every host
  derives the same rings. A result is a nonzero-fill set of rings. Limits, per outline: 4,096
  segments per result, depth 8, 16 operands and its own boolean work; a document holds any number
  of outlines. Exceeding one, or offsetting a point past plus or minus 4096in, is problem 3017; a
  reference cycle or an unknown name refuses the whole graph, located. Editing a result means
  editing its operands, or **Convert to path** in Layers, which writes a declared boolean's rings
  as its value, a `\path` of straight segments (an empty result has none, and refuses).

Clipping restricts paint and nothing else. A frame in a clipped group keeps its line breaks, its story, its
thread and its reading order: a circular clip around rectangular text is a painting operation.
Composing text inside a circle is a shaped frame's (`\frame(shape:)`, LANGUAGE "Shaped frames"),
and setting it along a curve a path frame's (`\frame(along:)`, LANGUAGE "Text on a path").

### Masks

`\artwork(a){...}` is a root declaration of an ordered composition that paints nothing by
itself. It holds drawn shapes, `\image` and `\group`, and no text. `mask: a` on a group uses the
alpha of that composition, painted in the group's local coordinates: painted is visible, unpainted
is hidden, a PNG's alpha gives the gradations and its colors do not matter. Only alpha masks exist.
A masked figure keeps its caption, id and alternative text; masking changes pixels, not meaning.
An artwork that reaches itself refuses as a cycle.

### Images: file, natural size, fitting and cropping

An image's [file](LANGUAGE.md#image-files), its subject, supplies the original bytes and its
natural size, and neither placement nor a group's clip or mask changes its identity or its bytes. The natural size is the file's pixels at their stored resolution: a PNG's `pHYs` chunk in
pixels per metre, times 0.0254 exactly, or a JPEG's JFIF density per inch, or per centimetre times
2.54 (else its EXIF resolution, else its XMP `tiff:` resolution, in the same units), or a TIFF's
`XResolution` and `YResolution` in the same units, gives pixels per inch on each axis, and without
one, or with one that states only an aspect, it is 72 ppi. A JPEG paints as a PNG does, opaque; a
TIFF too, with its alpha if it has one. The size is of the picture as shown: a photo whose EXIF
orientation asks for a quarter turn (5 to 8) is as wide as its stored picture is high, and it
paints turned, in the preview and the PDF alike, so a phone's upright photo is placed upright. A PDF's page has no pixels: its natural size is
its box (`pdf-box:`, the crop box by default) as shown after its rotation, in points; an SVG's is its
`width` and `height` (CSS pixels of 1/96 inch when unit-less), or its `viewBox`. The graph
reads it from the file's header, or the PDF's page, when it locates the file; a file whose header
does not read is problem 3064, at the image, and a PDF page has its own refusals there
([LANGUAGE](LANGUAGE.md#image-files)).

| Form | Meaning |
| --- | --- |
| `x, y` | The whole image at its natural size. |
| `x, y, width` or `x, y, height` | Scaled in proportion: the other length follows the natural aspect, exactly. |

`width` and `height` together are problem 3013 at the one written second: the
way to fit an image to a box is its group's `width`, `height` and `fit`, and `content-align`
places it there. Placing a 1000 by 500 image in a group of 300 by 300 gives 300 by 150 under
`contain`, 600 by 300 under `cover` and 300 by 300 under `stretch`. The fit decides placement only
and clips nothing; `clip: bounds` on the group clips to its box. The usual cover crop is therefore:

```litryn
\group(x: 1in, y: 1in, width: 3in, height: 2in, fit: cover, clip: bounds){
  \image("images/river.png", x: 0in, y: 0in)
}
```

A crop of a source rectangle is the image's own placement inside its group's box, with no
source-pixel field to resolve: the window is the box, and the image's `x` and `y` are where it sits
behind it.

```litryn
\group(x: 1in, y: 1in, width: 2in, height: 2in, clip: bounds){
  \image("images/river.png", x: -0.5in, y: -0.75in, width: 4in)
}
```

The editor's image tools write exactly these. **Crop** edits the image's group when the image is
its only child and the group's own transform is at most a translation, with no mask and no clip
but `bounds`: the window's corner moves the group's `x` and `y`, its size is the box, `clip: bounds`
is written and any `fit` and `content-align` go; the image's `x`, `y` and `width` are where it sits
in the window. Otherwise it wraps the image in a new group, `\group(x:, y:, width:, height:,
clip: bounds){…}`, the image's coordinates becoming the window's, in one checked edit. **Fit**
(contain, cover, stretch, with a content-align) writes the fit of the image's only-child group
when it has a box; otherwise the image's rectangle becomes a box (that group's, moved to the
image's corner, or a new group's) and the image moves to `x: 0in, y: 0in`, so nothing moves until
the box changes. None removes the fit and its content-align. **Fit once** writes the fit of the
image's group, contain or cover, as the image's own `x`, `y` and `width`, and removes the group's
`fit` and `content-align`; the group keeps its box and clip. Dragging an image whose group fits
it moves that group (Layers' move: its `x` and `y`, or its `translate` under an effect), since the
group places the image; resizing it there refuses, as the size is the group's box. A refusal names its reason:
`no-fit` when no group fits the image in proportion (Fit once, or a crop of a stretched group), `relationship` when a field it would write
reads a shared value or an artwork input, `coordinates` for a crop under a fitted group (which
would fit the window and the image again with the rest), and the ones every Layers action has. An
image has no adjustment field: a brighter or higher-contrast photo is a new image, its own PNG
beside the original (LANGUAGE_12 §11), as `river-brighter.png` is in
[composition](../examples/composition.litryn). Capturing one in the editor is pending.

### Bounds

Each purpose has one bound, derived, and none of them is authored:

- **Layout.** Only frames and figures take part in layout. A frame's region is its authored box in
  local coordinates, whatever transforms or clips it. A figure's layout size is its declared
  `width` and `height`, whatever its artwork paints or overflows.
- **Painting.** The transformed, clipped extent of a node; used only for inspection.
- **Selection and handles.** A leaf's authored box, mapped through its accumulated matrix; a group's
  is the union of its leaves' in its parent's coordinates, and it is never an origin.
- **Hit testing.** The leaf's visible box: its authored box (an image's placed rectangle) under the
  matrix. Native text geometry is in a frame's local coordinates, and each line knows its frame. The
  pointer maps through the frame's inverse matrix into a native query narrowed to that frame, and
  caret and selection draw under its matrix, so any invertible frame takes text where it paints.

Transforming composed text differs from resizing its frame: `scale` paints the same lines larger;
changing a frame's `width` recomposes it. No group action rewrites a font size or reflows a frame.

### Reusable compositions

An `\\artwork` is a named composition that paints nothing by itself. It holds drawn shapes, images, groups,
uses of other artworks and repeated text. It is used by writing its name as a command (LANGUAGE_12
§3): `\\brand(x: 1in, y: 1in){Title}` places the whole artwork in a page, group or another artwork,
and a page's or paginate's `decorations:` paints it on every page. A starter is a file copied once; a
use stays live, so editing the artwork changes every use.

- **Position.** A use takes `x` and `y` (zero when absent), and Move writes them. To turn, scale,
  clip, mask or fade one, put it in a `\\group`. A use has no id: an artwork named like a built-in
  command (`frame`, `group`, `story`, …) is refused at its name, and a name in a page body that is
  neither a command there nor a declared artwork is refused at the name.
- **Repeated text** is `\\frame(x:, y:, width:, height:, style:?){...}` in the artwork; an id, written
  first, is optional and names one text of the artwork. Each use on each page composes its own copy, inside the artwork's groups, which may
  hold `\\page-number`. It consumes no story: a frame in an artwork always holds its own text, and
  one without refuses, because a story can be read from one place only. A use with text cannot be
  placed inside another artwork.
- **A use's own text** is its body: a frame whose whole text is `\\body` shows it, and shows nothing
  for a use without one (a decoration has none). There is no override of an artwork's parts: change
  the artwork, give the use a body, or set one of its inputs.
- **Inputs.** `\\artwork(brand, inputs: (rule: 4.5in, tone: navy))` declares a length and a colour
  with their defaults (the default's type is the input's: a colour, a tint or a spot by name or
  written out makes a colour input, a gradient a paint input); `tone: color` or `tone: paint` is
  required instead, and every use, and every decoration as a call, gives it (problem 3196 at a use or
  a bare decoration that does not, and at `mask:` naming the artwork, whose mask paints defaults). A frame, drawn shape or image of the artwork may take a length
  input as its whole `x`, `y`, `width` or `height`, or a coordinate of a line's `to:` (`to: (x: rule,
  y: 0in)`); a drawn shape (a rectangle, an ellipse, a line, a path or a drawn outline) may take a
  colour or paint input as its whole `fill:` or the paint of its `stroke:` (`stroke: tone`, `stroke:
  (paint: tone, width: 2pt)`). A use gives its own, `\\brand(x: 1in, y: 1in, rule: 3in, tone: rust)`,
  read in the calling document's names: a colour input takes a colour, a paint input a colour or a
  gradient, and neither `none`. Decorations named bare take the defaults. An input read anywhere
  else (a group's fields, inside arithmetic or a gradient, a frame's paint, a nested use), one named
  like a use's option (`x`, `y`, `anchor`, `layer`, `style`, `alt`, `rotation`, the wrap options),
  and a use naming an input its artwork lacks are located refusals. Inputs of other kinds (angles,
  strings, choices, lists, outlines) and other required types are refused at the input for now.
- **Decoration entries** may be calls too: `decorations: [\\folio{Field Notes}]` or
  `[\\head(rule: 4in){Results}]` give that artwork's inputs and body on every page it decorates. A
  decoration stands where its artwork's leaves do, so it takes no `x` or `y`.
- **Identity.** Text rows a use derives are `@page/artwork:k/leaf`, its k-th use of that artwork on
  that page; a decoration's are `@page/artwork/leaf`. Both are read-only and generated. In the editor a
  use is addressed by its node, valid at one revision, and Layers names it by its artwork.
- **The use inspector.** Selecting a use in Layers lists its artwork's inputs, each showing the
  value this use gives, as written, with the default as its placeholder. A field takes any value
  of its kind written as in Source (`2.5in`, `rust`, `(r: 160, g: 70, b: 40)`, a gradient), and
  replaces this use's value whole, even one naming a shared value: the field shows that name, so
  replacing it is the author's choice. A value not given yet is written after the use's last
  option, or in a list of its own (`\\tag(tone: rust)`); an empty field removes the value, and with
  the last option its parentheses. Each change is one source edit and one Undo step, proved to
  resolve first: a value of another kind, or a required input left empty, is refused with source
  unchanged. A value longer than a line, or a use in another file of a book, is edited in Source,
  as are a decoration's inputs, written in its `decorations:` entry.

[reusable-header](../examples/reusable-header.litryn) uses one header twice with two titles, and
decorates a paginate with a folio; [decorations](../examples/decorations.litryn) decorates two
designed pages.

### Non-printing layers

`\document(layers: [art, notes], default-layer: art, non-printing: [notes])` names document layers
whose content is not part of the output (LANGUAGE_12 §7, §12; InDesign's "Print layer" off). Each
name is a declared layer, once (problem 3054 otherwise, and for `non-printing:` without `layers:`).
It applies by layer: a page's top-level child on such a layer, with everything it holds, a
decoration whose artwork paints there, and a paginate whose `layer:` is one. Output has no other
switch: an object has no `output:` field and `litryn compile` no `--output` option.

| Concern | Content on a non-printing layer |
| --- | --- |
| Layout | Unchanged: it lays out as on any layer, its frames take their text, and the page count is the same. |
| Editor | Shown and edited like any content; Layers marks its rows "non-printing". |
| PDF, standalone SVG and facts | Not painted: its graphics, images and text lines are left out, so no glyph, text, link or named destination of it is written. Layout facts keep its pages and frames, and give its stories an empty display and none of their lines. |
| Tagged PDF | Not tagged: nothing of it is marked content, and an element left with nothing placed has no place in the structure tree. |
| References | Not a target: a `\ref` or `\link` naming a heading or figure there is a located problem at the reference (2003), which blocks export. |
| Reading order | Not read: its stories are not in reading order, so their headings and figures are not numbered. |

A story's frames are all on printing layers or all on non-printing ones: a story set partly in each
is problem 3065 at the first frame that differs (one story read partly in output is pending).

**Layers → Document layers** lists the layers, top first, each with a **Non-printing** checkbox:
one checked edit of `non-printing:`, one Undo step; clearing the last removes the field. Hide and
Isolate in Layers are a different thing: workspace-only, marked in the panel as temporary, and never
in the source; hidden content is still exported.

### Decorations and pages of their own

A paginate's pages are edited three ways, each with its own scope:

1. **Every page:** edit the artwork a decoration names, once.
2. **Which artworks:** the page's or paginate's `decorations:`, in Publication → Decorations or in
   source. Decorations by page (`first:`, `rest:`) are edited in source.
3. **A page of its own:** a `\page(...){...}` written in the text, placed after the page its
   position falls on (see [Pages written inside a paginate](#pages-written-inside-a-paginate)).

There is no per-page override of a decoration: give the page a different list, or let its text
read the page. In Publication → Decorations, choose an artwork and one of its text frames:
**Insert running head** writes `\ref(\heading(level: k), which:, show:)` at the end of the
frame's text, with the heading level (or any), which heading (the last on an earlier page, the
first or the last on the page) and what it shows (title, label or number) chosen beside it, and
**Insert page count** writes `\page-count`; each is one checked source edit and one Undo step
(operation 90). A frame whose text is `\body` (each use's own) or not written in braces is
refused. On the page both are read-only, as all repeated text is.
[running-heads](../examples/running-heads.litryn) puts the chapter's title and its first section
in a head and counts the pages in the folio.

### Group editing with effects

| Action | Neutral group | Translate only | Rotate, scale, fit, clip, mask, opacity |
| --- | --- | --- | --- |
| Group a contiguous run | Geometry and leaf paint order preserved | | |
| Ungroup | Children replace it unchanged | Translation distributes to the children, exactly | Refuses: its meaning has no flat form |
| Move | Each leaf's `x`, `y`, once | Writes the group's `x` and `y` | Writes the group's `x` and `y` |
| Reparent across coordinates | Rewrites `x`, `y` by the exact translation between the two spaces | Same | Writes a `matrix:` on a group that keeps its appearance; a leaf, which holds no matrix, refuses |

A move's delta is in the coordinates of the moved object's parent, for the Layers Move control, a
canvas drag and the SDK alike, so a drag under a rotated or scaled ancestor maps the pointer through
that parent. A leaf writes its `x` and `y`, which are those coordinates; a group with an effect
writes its own `x` and `y`. Resizing stays in the object's own coordinates.

Reparenting keeps world geometry wherever a translation or `matrix:` can state it. It does not keep
appearance in general: the object joins the new parent's clip, mask, opacity and paint position, and
leaves the old one's. Opacity is never distributed, and a clip or mask the object left is not
reconstructed on it.

A fitted group fits whatever it holds, so what changes its children changes its scale. Reparenting
into a fitted group (or anywhere under one) refuses (`coordinates`): its appearance there could not
be kept. Leaving one, a group takes a `matrix:` that holds the fit and a leaf refuses, as across any
scale; the children that stay are fitted again without it. Deleting or moving out what would leave
a fitted group with no leaf to fit refuses (`effect`); a remaining leaf with no area, a line alone,
is not caught there and the document then refuses at the group (problem 3063). Layers shows a group's Width, Height, Fit and Content align,
and `bounds` among its clips once it has a box; removing the box removes its `fit`,
`content-align` and `clip: bounds` with it, and removing the fit its `content-align`.

Moving stops at the first effectful group or placed object, so nothing moves twice, and derived
text and anchored figures move with their frame. Deleting a placement keeps story text and repairs
frame links, as in [Layers](#layers). Group opacity is never distributed to children.

## Tables

A `\table` is story text like a list (LANGUAGE "Tables"): its cells are paragraphs of the story,
so they are composed, shown, inspected and edited as the story's other text, each at its cell's
width. A table resolves once, against the thread's narrowest column (columns of one exact width
round a unit apart), and is painted from each column's left against the same measure. Layout gives each cell paragraph its cell as a box would its insets (it narrows the
measure by the column's width outside the cell and the cell's insets, and moves the lines to the
cell's left edge), and places a row's cells side by side from the row's top: the composer, the
placement check and glyph geometry all rewind to the row's top for each cell, end the row at its
deepest cell or its least height, and then move each centred or bottom-aligned cell's placed
lines down within the row. A row's paragraphs keep together and it breaks from the next row:
each row is a keep group of its own (header rows with the first body row, the last body row with
the footer rows, a caption with the row beside it), so a row that does not fit moves, as a kept
paragraph does, through the optimizer's floors, and one taller than any column is overset. The
optimizer asks again whether a row overflows wherever its group opens. A cell spanning rows
(`litryn_paragraph_flow.row_spans`, per paragraph the rows its cell spans when more than one) chains its rows into one keep
group; the optimizer and `place_plan` leave it out of its first row's depth and make the last row it
spans at least as deep as it reaches (aligning it there), and glyph geometry lets the rows beside it
start above its lines; paint takes each part's rows one below another and a spanning cell's rect
down to its last row's foot. A spanning table (`span`) gives each of its paragraphs, and its
caption, its span, so they are set in the span band text layout makes; its columns resolve against
`litryn_text_layout_span_measure`, the band's measure, which paint takes too
(`table_spans`), and a span band continuing past a region's end continues the table spanning.
`place_plan` checks each
row in one column at its floor, its cells at its top. A row opening its keep group whose lines all
went on past its region opens there through a floor of its own (`table_redo`), so placement sees
every row move by a floor. Header and footer rows (`litryn_paragraph_flow.row_roles`): the
optimizer learns the header rows' extent as they close and opens every body row that follows a
body row in another region that far below the region's top; once the table has broken it learns
the footer rows' extent as the table closes and, when that is more than was held back, places the
table again from its keep group with every body row ending that far above its region's end (one
more pass of the table's rows, through the plan store). `place_plan` re-derives both apart from
the optimizer: it measures the header rows where they stand, requires a continuing part to start
at its column's top below that extent, records where each part before a break ends and checks the
footer rows' extent fits below each. Repeated rows that leave a continuing column no room, or
header rows taller than the column at whose top they stand, refuse the table at its first row
(`LITRYN_TEXT_LAYOUT_REFUSAL_TABLE_ROWS`, problem 3089). Paint: each part a column holds is
painted as a table (`collect_table`: a part per column its placed rows stand in, anchored at its
first line), with the header rows moved to a continuing part's top and the footer rows below an
earlier part's last row; their lines are recorded (`litryn_native_table_repeat`: line, page,
offsets, the anchor line before or after which they paint) and the scene places them among the
publication's lines for the paint (`litryn_text_svg_line.repeated`, `litryn_text_svg_repeat`):
SVG, PDF (untagged pagination artifacts, no link), raster and the editor's paint draw them like
any line. The inspection holds a band over each repetition, a blank region across its column
recorded on its anchor line, generated and read-only (`EDIT_REPEATED`, no edit target;
`litryn_inspection_capture_bands`; a page holding one is built, never passed through), so a point
there finds the repetition and takes no caret, as a repeated furniture line does. While a
document repeats rows every page's paint key is computed afresh and no line's paint is copied
between publications. Balancing (`column-balance`) leaves a frame whose balanced
lines would hold a table's as the flow placed them; a split paragraph's lanes before or after a
table are placed by the ordinary flow there too. A cell's paragraph is never split: text layout
refuses lanes on it (`LITRYN_TEXT_LAYOUT_SPLIT_PARAGRAPH`, problem 3083), and the optimizer and
pagination refuse a plan that holds both. The table's, rows' and cells' boxes and rules are painted as
paragraph boxes are, behind the text, from the placed lines and the cells' insets.

A turned cell (`rotation`) is composed upright and its glyphs turned in glyph geometry
(`litryn_glyph_geometry_request.cell_turns`, `cell_edges`, `cell_measures`), as a path's are, so
every paint path draws them turned and its lines are turned
(`litryn_glyph_geometry_line.turned`): unsigned for reuse, read-only in the inspection (their
glyphs' turned outlines, no edit target) and holding no edit stop, so no caret reaches them by
pointer or keyboard. Half a turn stands each glyph at (start + end - x, top + bottom - y) of the
block its cell's lines make. A quarter-turned cell's measure is learnt in text layout from the
cell's own text: the widest of its lines set unbroken over all its paragraphs, each line from its
start or a mandatory break to the next evaluated as the search evaluates that edge, the least
measure at which it has no overflow, its first line's first indent added, never below one unit
(`litryn_paragraph_optimizer_unbroken_widths`, a probe like the first-line one; `learn_turned`
writes it to `litryn_paragraph_flow.cell_measures` and paragraph identity word 17; never
position-free for plan reuse). Its paragraphs are measured at it and break only at their mandatory
breaks (`litryn_optimizer_turn_barred`, in the exact search and the complete-search oracle alike);
the optimizer stacks its lines from the row's top in the virtual overset suffix, unbounded, and at
the cell's close stands them in the row's region, the cursor back at the row's top (`turning`,
`turn_top`), the cell ending its top inset, measure and bottom inset below the row's top as an
upright cell's end does (it may move its row to the next region); `place_plan` mirrors it
(`place_turned`, `table_row.turn_end`) and aligns it in a deeper row by what the row leaves below
that end; glyph geometry turns its lines in that measure and writes it on each of them
(`litryn_glyph_geometry_line.turn_measure`), from which paint measures the cell. Spanning rows,
that end is the last row's as an upright spanning cell's (`span_ends`, `table_row.span_end`,
paint's `span_down`). A link's PDF annotation on a turned line turns its box with the line's
first cluster's turn (`pdf_fragment.turn`; a cell's lines turn as one block by whole quarter
turns, so the box stays exact and axis-aligned). A strike, underline or overline on a turned line
is the upright rule (its extent, baseline and the face's stroke) carrying its line's turn
(`litryn_text_rule.axes`, `place`, `anchor`, any of its glyphs' turns, the line being one rigid
block), and the writers stand its box turned (`rule_box`: its two opposite corners turned, an exact
rectangle by whole quarter turns) in SVG, PDF, the scene and its raster; a repeated header or
footer row moves the turn with the line. An inline picture on a turned line carries its cluster's
glyph's turn (`litryn_native_figure.axes`, `place`, `anchor`), and paint opens its scope with that
turn as its map (`figure_paint`), so every writer draws it turned. Glyphs then stand at
(start + v, t + measure - u) turned to (0, -1), or (end - v, t + u) turned to (0, 1), u and v from
the cell's content start and first line's top t. Presentation refuses a cell whose turned lines
do not fit across it, and a list in a turned cell (its hanging marker), at the item's text
(`LITRYN_TEXT_LAYOUT_REFUSAL_CELL_TURN`, problem 3155).

## Maths

Maths belongs to its text: `\( … \)` is one object of its line, as an inline anchored object is,
whose box (width, height above the baseline, depth below) is its layout's in its maths face (the
release's, or the family `math-font` names); its line grows to hold it, and it moves with its text through frames and pages.
Inline maths longer than its line breaks after a relation or a binary operator as TeX breaks it
(LANGUAGE "Maths"): each piece a box of its own, cut from the one layout, the next line starting
at its next atom. An
`\equation` is a paragraph of its own among its text's lines: centred on its column's middle, its
number, when numbered, ending at the column's end; in a note, a list item or a quote its column is
the note's or the item's, indented with it. Generated text that reads a title (a contents entry, a
running head, a title reference) sets the title's maths again as an object of its own line. Neither is a page-tree object or paints
anything of its own beyond its glyphs and rules, which paint with its text (LANGUAGE "Maths").

## Figures and placed images

The two placements are different source, and the inspector says which one you have: a
figure reports "Follows text in story X"; a placed image reports "Stays on page P (page N of
F)". Neither is ever converted silently. There is deliberately no "Place on page
instead" or "Follow text instead" action: a figure is story Content with a caption, id and
number and no position, while `\image` is a page tree child with exact page geometry and no
caption, so a conversion would have to invent geometry or discard caption, id and references.
Delete one and add the other when the placement really should change.

A figure's body holds its picture, a group whose box is the figure's:
`\group(width:, height:, fit:, content-align:, clip: bounds, alt:){\image("file")}` paints the
file's image at its natural size from the box's top left, or fitted into the box as any group fits
its children, clipped to it with `clip: bounds`; `\group(width:, height:, alt:){\name}` paints the
named `\artwork` with its origin at the top-left of the box. The image takes its file and `sha256:`
only. Either way the figure's layout size is exactly that `width` and `height`; with neither, it is
the picture's natural size (LANGUAGE "Figures"): the file's, read again when other bytes are
supplied under its path (a retained story's key holds the natural size of each file its text
names), or the
artwork's far corner from its origin. The picture may be written directly instead of in a group:
a bare `\image("file")` at its natural size or scaled in proportion by one length, or an
artwork's use, `\name(alt: "…")`, at its natural size, which takes no other option. Its caption is
set above the picture when written before it and below when written after, and read in that order
in tagged PDF.

A figure's width, height and alternative text, written on its picture, and a first id, written on
the figure, are checked source writes from the inspector (a use written directly takes only its
alternative text, a bare image one length at a time); an existing id changes only through
Rename id, which keeps its references. A size is one exact positive length such as `3in` or `72pt`; a spread value that
could hold comments refuses. The figure and its caption are one keep group. The object
paragraph takes no caret: selection reaches a figure through the Outline or its source.

## Source ownership and editing

Source bytes and one reversible journal are authoritative. Generated pages and frames
are derived on every composition; they are never written to source, saved or recorded
as Undo steps. Typing across a page boundary and undoing restores the original page
count by recomputation, and the same bytes always compose to the same layout whatever
the edit history. Text on a generated page edits its paginate's text through the existing
native provenance. Generated geometry is not editable as a frame: editing the paginate changes
every occurrence, as a checked source edit.

Checked planners change only the owning values:

- A paginate field replaces its value, or inserts the field after the subject when it was an
  omitted default.
  An unchanged value is no edit.
- Frame threading and declarations are edited as before. Page reordering moves a page or
  paginate declaration, with its whole body, as a unit. A new object becomes the last child of
  its page's body; a generated page takes none, so the planner refuses it. Moving an object to
  another page moves its declaration with any changed values. A new page follows the last
  declaration with the reference page's paper (a generated page's is its paginate's).

Comments, BOM and unrelated bytes survive. Planners write terminating fractional inches
as decimals (`0.75in`) and other exact ratios as quotients (`1in / 3`).

### Relationships

A field whose expression reads a [shared value](QUANTITIES.md#shared-values) is an authored
relationship, and no planner overwrites it, however it was asked: a canvas drag, a resize, Layers
Move, a reparent, the inspector and the SDK all refuse, with the stated reason `relationship`; a canvas
gesture asks before sending anything. A field that is not
changed is not touched, so a frame with a shared `x` still takes a new `y`. There are two ways on, and
they are separate decisions:

- **Change the shared definition** replaces the value's expression in its `\let` binding; every
  reader follows. It is refused, with nothing written, if the proposed document would not resolve,
  and a library's value is edited in the library.
- **Use a fixed value** replaces that one field's expression with the exact value it has now. Nothing
  moves; the next edit then applies to a plain literal, and Undo restores the relationship. After a
  gesture, **Use fixed values and apply** does both: one Undo step for the fields, one for the gesture.

The inspector's **Shared values** section reads the graph: each value's exact result and how many
places read it, and for a selected object which of its fields read which value.

Moving a whole declaration without changing its values, such as restacking, reordering pages or
a reparent between neutral groups, keeps its relationships as written.

## Source-authoring assistance

The governing rule: a control writes ordinary source through a checked native planner,
saved source compiles identically with `litryn compile`, and no editor state supplies
document meaning. [INVENTORY](INVENTORY.md#gui-controls) classifies every control.

**Starter files.** *File → New* copies an ordinary source file from `examples/starters/`:
`blank` (one empty paginate), `report` (one paginate, with heading styles),
`fixed-page` (explicit page and frames) and `editorial` (fixed cover with a declared image, a
body `\paginate`, fixed back page).
Creating one copies its source bytes and the files its images name into a new document with
empty history, through ordinary Open. There is no live relation and no template
registry: editing a starter affects only future creations, and the document composes
without knowing it had one. By convention the editor then places the caret at the first
editable position of the first declared text with a placed region; that is a selection,
not source, and with no placed region there is no caret.

**Copies: a master page, a detached decoration, a mask.** Three page tree actions write a copy
once, one Undo step each, and leave no relation behind (LANGUAGE_12 §4, §7, §9). *Master page*
copies a designed page's top-level content into another designed page, after the target's own
content of each layer (so the declared layer order holds), every copied id made unique by a `-N`
suffix (`column` becomes `column-2`), a frame a story shows joining the end of that story's
`through:`, and the master's own `decorations:` value written as the target's (a master with none
leaves the target's alone). *Detach a copy* copies the artwork of a designed page's last decoration
into the page where it painted, each top-level child before the page's own content of its layer,
and rewrites the page's list with the remaining entries as written (an inherited list becomes the
page's own). It refuses a decoration a later one paints over, a record by page, an artwork with
inputs, a use entry with inputs or a body, an artwork frame of a story, a `\body`, and a call of a
declared command: a Lua command may read the page number, which only repeated text may, and the
graph cannot tell which do. *Mask* writes `mask:` on a group, on the group holding a leaf alone, or
on a new `\group(mask:)` wrapping the leaf; a leaf that writes its own `layer:` refuses, since a
group around it would nest it.

**Fit frame to text** and **Extend to fit** are explicit snapshot actions on the finite
thread containing the selected frame. They measure by composing proposed source in
memory through the canonical compile route, with the session's fonts, resources and
evaluation trust, and commit plain source as one Undo step. Nothing reruns them on Open,
render, export or Undo, and no constraint remains. A browser metric or an earlier
publication is never a measurement.

- *Fit* changes only the `height` of the thread's last frame (an auto-size frame, with no
  `height`, already fits and is left unchanged): the smallest height, in
  steps of 0.01in, at which the story is not overset, also when that shrinks an
  underfull frame. Binary search over those steps, between the frame's inset and the
  bottom of its page; the written height is always one that was composed.
- *Extend* adds explicit `\page` and `\frame` declarations until the story is not
  overset, using the fewest pages. Each page copies the paper of the last frame's page
  and goes directly after it; each frame copies the last frame's box and, as written, its own
  `fill:`, `stroke:`, `corner:`, `overprint:`, `column-rule:` and `style:` (what it takes from
  its style comes with the style), and the story's `through:` list names them after its last
  frame. A comment inside a value it would copy refuses the action. A new page has no id (nothing names it); a
  frame's id is the first free `frameN`. Blank pages and other objects
  stay. At most 16 pages per action; if the text is still
  overset the whole action refuses and adds nothing. Generated declarations follow the
  generated source format.

Both refuse with a stated reason and no change: the last frame would receive no text at any
height; the text does not fit
the tallest height its page allows; the last frame sits on a generated page (Extend);
a proposal does not compose; the document needs evaluation trust; 24 compositions were
reached. A plan is bound to the exact source, resources and trust it measured and is
refused as stale otherwise.

## Layers

The Layers section of the Pages panel shows the selected page's resolved tree, front at the
top. The SDK has the same actions as the `page-tree` command. Each is one checked source
transaction and one Undo step, keeps every unrelated byte, refuses a stale revision, and
refuses with a stated reason and no change.

| Action | What it writes |
| --- | --- |
| Reveal | Nothing. Selects the declaration in source; a derived row reveals its owner. |
| Forward, Backward, To front, To back | Moves the declaration within its siblings, never out of its group. |
| Group | Wraps a contiguous run of direct siblings in `\group{…}`, two insertions; a group has no id, so a name given refuses. Geometry and leaf paint order are exactly preserved. |
| Ungroup | Removes the group's delimiters: children replace it in order, coordinates and paint unchanged. |
| Reparent | Moves the declaration to the end of a group or of the body within the same body, landing frontmost there, so appearance may change. Between neutral groups its bytes are unchanged; across a translation its coordinates are rewritten by that exact delta so it stays in place. |
| Rename | A frame's id and the `through:` entry naming it, together. A taken or invalid name refuses. A group, an image or a drawn shape has no id: there is no name to change, so Rename is unavailable for it and the action refuses it as derived; it never writes an id. |
| Move | Adds one exact delta, in the parent's coordinates, to the `x` and `y` of each placed object selected, each once (a line's `to:` is in its own coordinates and stays), or to a group's own `x` and `y` when it has an effect. Sizes, insets, columns, threads and derived contents stay. One invalid member refuses the whole move. |
| Delete | Removes the selected subtrees and, in the same edit, their entries in each story's `through:` list, so a thread stays whole. Story text stays, unplaced if no frame remains. |

Selecting a group together with its member refuses. So do a noncontiguous Group, because
something paints between the members and no restack is implied; moving into your own subtree;
any target on another page, occurrence or body; and a derived row's id: a paginate's text, a
decoration or its repeated text. There is no group duplication: Duplicate copies
one drawn shape (its whole declaration) or image, with no id (a frame gets a fresh id).

**Rows without an id.** A group, an image and a drawn shape are listed by what they are,
`Group`, `Image river.png` (its file's name), `Rectangle`, `Ellipse`, `Line`, `Path` or `Shape`,
and addressed as `#N`;
**Into** lists each group as `Group #N`. Its workspace state (selection, Hide, Isolate, Lock) lasts while
the tree keeps its shape: after a change that adds, removes or restacks nodes, N may be another
object, so that state is dropped.

**Comments.** A comment line beside a node stays where it is when the node moves, since it is
the parent's trivia. A comment inside a moved or deleted declaration goes with it. Ungroup
leaves comments from the group's braces in place, now in the parent; one in its argument list
would be lost, so that refuses. A comment in a value that must be rewritten refuses. Page
reordering moves comments in a page's body with it. Changing an image's or shape's page in the
inspector refuses when its declaration holds a line comment; **Reparent** does not leave its page,
so move such a declaration in source.

**Decorations.** A decoration is a read-only row, `artwork (decoration)`, painted before the
page's own rows; its text rows are read-only too. Its canvas copies take no handles: edit the
artwork, or the list in [Decorations](#decorations-and-pages-of-their-own). Body text is a read-only row
that reveals its paginate.

**Workspace state.** Hide, Isolate and Lock are held in this tab, keyed to the object's
identity. They change no source, export, capacity or composition, take no Undo step, and are
never saved; a rename follows the object and an identity that disappears is dropped. A hidden
or isolated-out object is not painted in the preview and takes no canvas handle or text click.
If it held the current selection or caret, that is retired. A lock stops canvas selection and
any panel action with a locked member, whole; it is protection from accident, not access
control. A hidden frame's glyphs and rules are found through the native line ownership each
page carries, so hiding one of two overlapping text frames leaves the other's text in place; its
own paint, the fill and stroke of its box, its column rules and its paragraph boxes, through
the paints the page section lists by frame, so it goes with the frame's text. A frame inside an
artwork paints its box among the artwork's leaves, and that box is listed with the text row of its
use, so hiding the row (`t (repeated text)`) hides that use's box and text and nothing else.

## Workspace

**New** opens the blank starter, one empty paginate on its first 6in by 9in page, ready to
type. The canvas, Pages panel and contextual inspector work on the same document; Source and
Split are presentation choices. The Pages panel marks generated pages with their paginate and
occurrence (`guide · 2`, identity `@guide/2`); their geometry is changed for every occurrence
through **Edit pages**. Placing an object on a generated page states that it keeps that
page. Unplaced stories, overset and continuation outcomes other than `ready` are shown in the
status and inspector. The
[Continuous pages walkthrough](EDITOR_QUICKSTART.md#continuous-pages-walkthrough)
exercises growth, Undo and Edit pages.

**Writing** and **Design** are two views of the same document, with no conversion and
no product mode. Writing is Document view focused on text and styles, with canvas tools,
Pages and object properties hidden; Design shows frames, threads and placement. Both
show overset and unplaced stories in the toolbar and say whether an edit changes a
shared style or paginate or one local object. The choice is browser-local and is not a
composition input.

## Limits

- **Document capacity.** Search allowances are cumulative per preparation, not
  universal character/page limits; [STATUS](STATUS.md#current-limits) has measured
  floors. No silent line-composer downgrade or larger retry is used.
- Fit-first paragraphs of one measure inspect only predecessors that can still fit,
  including under `hyphenate:true`. Score-only selection, and font expansion,
  tracking or optical margins, inspect every predecessor/destination pair, so a long
  single paragraph can exhaust the 262,144-edge allowance.
- Threading across frames of differing measure keeps one search state per reachable
  placement until the last measure change. Short paragraphs compose; long ones can exhaust
  the edge allowance. Choosing the line composer for such a story is an explicit, undoable
  repair. The maintainer decided (29 November 2026) that such a story composes without a wrap
  too, as paragraph windows let a story with a wrap ([ROADMAP](ROADMAP.md#open-decisions));
  that is pending.
- Beside a text wrap, a paragraph that provably cannot meet the wrap or a change of measure (its
  best path's score bounds its line count, and that many of its tallest lines stay short of it)
  merges those states, as a story of one measure does, so a wrap on any page of a long story
  composes at about the cost of the story without it; a paragraph that may meet it is searched in
  full.
- List items and other indented paragraphs use their authored composer at their own
  narrowed measure; a generated marker is always one line.
- score-only's classic demerits do not rank overfull excess first: with almost no
  flexibility a paragraph can be set as one overfull line. fit-first ranks excess
  first.
- Planners insert a newly set field at the start of a declaration's options, after its
  subject when it has one: `\paginate(text,columns:2){...}`.
- A group's object style sets its `opacity`, `blend` and effects ([LANGUAGE](LANGUAGE.md#named-styles));
  its transforms, clip, mask and fit are its own options. Only [these operations](#visual-composition) exist: no luminance masks,
  blend modes beyond the sixteen `blend:` names, photo adjustments, or stroked or flipped shapes.
  A group in text (an anchored object) takes no `blend` yet.
- A list in a turned table cell is refused, and a quarter-turned cell holding a footnote's mark, in a spanning table or
  in text with an object at a column's top or bottom is refused at its text
  ([LANGUAGE](LANGUAGE.md#tables)).
- Anchored objects have limits: one in its line is refused in a heading, caption, note or a
  table's header or footer row, and with `align`; a margin note with a caption, `align` or no line after it, or leaving its page,
  is refused; one at the top or bottom beside footnotes, a table's header or footer rows, split or
  spanning paragraphs, the baseline grid or balanced columns is refused, as is any at the top,
  bottom or a margin in a list, note, table, heading, caption or paragraph box, and a table at the
  top or bottom ([LANGUAGE](LANGUAGE.md#anchored-objects)).
- Text wrap reaches text from every drawn shape, image, group and artwork use in a page's tree,
  its groups and artworks and on decorations, by its box or, for drawn shapes and groups of them,
  its outline. Refused where written: a wrap geometry, an image's outline, a wrap under a clip or
  mask, on a line, on an object written in text; and beside a wrap a table, split or spanning
  paragraphs, the baseline grid, a list, a drop cap, a first line's style or columns that balance
  ([LANGUAGE](LANGUAGE.md#text-wrap)).
- Generated pages hold only decorations; there is no older source format. Opening a file never
  converts it or grants evaluation trust.
