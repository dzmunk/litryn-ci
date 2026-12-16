# Language and publishing roadmap

The maintainer's accepted decisions that still constrain the design, each with its reason, and the
designs deferred. [STATUS](STATUS.md) is the account of what works and what is next; the owning
contracts state the rules. [LANGUAGE](LANGUAGE.md) specifies the language, and the
[requirements of EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md#requirements) bind every change.

## Accepted decisions

### Native vocabulary

Common document concepts (headings, quotes, lists, links, references, contents, literal text,
figures, tables, notes, equations, fields and text atoms) are reserved commands of the fixed
catalogue (`src/command_names.h`), not a declarative prelude: a prelude would add setup to every new
document and still need native layout owners. A reserved name cannot be declared; generated parts
(numbers, markers, reference text) are read-only. Forms: [LANGUAGE §3](LANGUAGE.md#3-the-vocabulary).

### Attachment by adjacency

Arguments and a body attach only when directly adjacent; whitespace, a line ending or a comment ends
the command. No attachment depends on the registry or on invisible whitespace, so a formatter never
adds or removes a gap at an attachment point ([FRONTEND](FRONTEND.md#commands-and-attachment)).

### Comments

In code `--` opens a comment anywhere on a line; in text only as the first text of a physical line,
followed by a space, tab, line ending or end of input, so prose dashes stay prose. Comments are line
comments only: there is no long comment, and `--[[` opens a line comment in code and is prose in
text. The token ledger stays context-free ([FRONTEND](FRONTEND.md#comments-and-lua),
[LANGUAGE §2](LANGUAGE.md#2-syntax-in-one-screen)).

### Literal groups

Literal text is a long-bracket group, `[[…]]` or `[=[…]=]` at any level, recognised wherever a
braced Content argument may attach and as a value, never by registration. One form serves every
payload, as a higher level holds any closer ([FRONTEND](FRONTEND.md#literal-groups),
[LANGUAGE](LANGUAGE.md#literal-text)).

### Semantic structure and logical order

Headings, lists, figures, references and notes are semantic roles. Logical order never derives
from paint order or coordinates, and a heading's appearance comes from named styles, so restyling
never changes a level, label, number or the outline
([LANGUAGE](LANGUAGE.md#numbering-logical-order-and-the-outline)).

### One owner for each fact

A `\paginate` owns its text and the pages that text needs, stories own text set in frames, pages
own physical geometry and order, frames own placed regions and threads, styles own presentation,
the ordered page tree owns paint order by sibling order alone, and checked transactions own source
changes. Hence: no `page:` or `z:` field and no identifier tie-break; the file root admits
declarations only, decided from grammar and schemas without executing anything; no story name is
privileged and empty source has no paginate, story, page or frame, so output needing pages reports
none rather than fabricating one. Hide, isolate and selection locks are workspace state keyed to
stable identity, with no source, export or authority effect
([LANGUAGE §4](LANGUAGE.md#4-the-two-models-and-how-they-meet)).

### One composable graphics model

Transform, fit, clip, mask, opacity and effects are properties of `\group`, not a family of nesting
commands, with one fixed processing order, so no spelling depends on which was written first and
nesting gives any other order. Inputs are explicit: a mask is a named `\artwork`, a boolean's operands
are its body, a clip is `bounds`, a geometry call or an outline's name; plain nesting never selects
an operation. A neutral group is the identity and emits no paint record. A crop is placement plus
its group's clip. Rotation materialises once to Q31.32 from a fixed integer series, and booleans are
integer arrangements on a 1/65536in grid, so every host agrees bit for bit and failure is a located
limit, never a wrong shape; **Convert to path** is the only way to edit a boolean's result. Output
participation is a layer's (`non-printing:`), and a page varies reused artwork by its decorations
list, a field or an artwork input, never by a per-page override
([LANGUAGE §5](LANGUAGE.md#5-visual-composition), [§7](LANGUAGE.md#7-pages-spreads-decorations-layers-output)).

### One owner of continuing text

`\paginate` is the one owner of continuing text and the pages it needs; "template" means only a
starter file copied at New. A story set in frames never continues onto generated pages, different
texts never compete for a destination, and what every page of a paginate repeats is its
`decorations:`. A separate design or sequence abstraction was decided against: it would be a second
owner of what `\paginate` owns. Generated pages derive from source and are never serialized or
recorded as history ([LANGUAGE §4](LANGUAGE.md#4-the-two-models-and-how-they-meet)).

### Inline and paragraph scope

`\format` only contributes text properties inside a paragraph; the paragraph scope is the separate
`\block`. Adding or removing an empty record therefore never changes structure
([LANGUAGE](LANGUAGE.md#inline-and-paragraph-scope)).

### References and fields

Labels, logical order and semantic counters resolve before layout from an index built from source,
in time proportional to its blocks; page-dependent fields resolve after composition. Repeated text
(decorations, artwork uses) is composed after the text owners and cannot change their pagination.
Page references in a text owner's own text settle by bounded recomposition with a deterministic
comparison and a visible outcome when they do not settle; callbacks never query final layout. A
missing or repeated label shows `?`, so editing stays usable
([LANGUAGE](LANGUAGE.md#link-ref)).

### Isolated extensions

A call is isolated: immutable output from declared inputs, fixed declarations and explicit context,
with no shared mutable VM state. A `\command` signature is data, so Open and completion inspect it
without running Lua; its body runs only after explicit trust
([SCRIPTING](SCRIPTING.md#declarations)).

### Compatibility identities and the release

Four identities stay separate: the source language, layout semantics, pinned resources and the exact
build. Accepting source needs only the language; reproducing a proof exactly needs all four, so a
layout, resource or build difference warns unless exact proof is required. Nothing is migrated on
Open. The release, which fixes the bundled data that decides pages besides the source, is chosen in
settings or by `litryn compile --release`, never written in the document
([PUBLISHING_SDK](PUBLISHING_SDK.md#project-and-profile-fields),
[LANGUAGE §7](LANGUAGE.md#7-pages-spreads-decorations-layers-output)).

### One publisher

`litryn compile` is the single standalone publisher, in C with no browser, session, journal or
writer lease, over the one library entry point the session's composition uses. Explicit invalid
configuration refuses; its exit status separates usage, document, layout, dependency, work-limit,
output-fitness and no-pages failures
([PUBLISHING_SDK](PUBLISHING_SDK.md#compile-flags-and-rendering-entry-points)).

### Project-local libraries

`\use(house, file: …, sha256: …)` reaches a library's names only qualified (`house.body`,
`\house.note`), with depth one ([LANGUAGE](LANGUAGE.md#project-local-libraries)). Decided with it:

- **No `as:`.** The subject is already the local name.
- **No unqualified access.** Collisions reduce to a repeated qualifier or path, diagnosed.
- **Live, not copied.** A pin in source would make every library edit an edit of every dependent;
  `sha256:` opts into immutability, and a portable project pins all library bytes by digest.
- **A call loads one setup.** A fresh VM per call with only its owner's setup keeps calls isolated;
  one VM holding every library's chunk would share globals across libraries and charge every call
  for all setups.
- **Library edits have their own scope**, not the document's journal: a library is a different
  Source.
- **Deliberately absent:** arbitrary filesystem `require` and macro frameworks
  ([Out of scope](#out-of-scope)); network packages and registered-to-registered dispatch are
  [deferred](#network-packages-and-registered-dispatch).

### Text lines skip ink

An underline and an overline break round the ink they cross by default, as the screen and the
page's SVG text draw them, so one page never mixes both; Han, Hiragana, Katakana, Bopomofo and Hangul
runs are left whole and a line-through is never cut. A house style that wants the unbroken rule of
book typography writes `skip: false` once in its style. One cut shared by every writer
([LANGUAGE](LANGUAGE.md#prose-and-formatting), [OUTPUT](OUTPUT.md)).

### Language rulings

The maintainer's rulings on questions the language left open; each owning contract states the rule.

- **`direction: ltr | rtl` is authored**, with the text's first strong letter as the default
  ([TEXT_COMPOSITION](TEXT_COMPOSITION.md#writing-direction)).
- **`hyphenate` defaults on** where a pattern exists for the text's language; where none does the
  text is not hyphenated, with warning 4041 ([LANGUAGE §6](LANGUAGE.md#6-styles)).
- **Footnotes draw a default separator rule** unless their style writes one
  ([LANGUAGE](LANGUAGE.md#notes)).
- **The page defaults are A4 paper and a 4mm gutter**
  ([LANGUAGE §7](LANGUAGE.md#7-pages-spreads-decorations-layers-output)).
- **Unequal-measure stories with no wrap are admitted**: paragraph windows open in a story of
  unequal measures with no wrap too, so a narrower middle frame composes; each paragraph crossing a
  measure change is searched twice, with no quota increase. Not built: such a story is refused
  ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#window-of-lines)).
- **`wrap: outline` on an image follows its alpha**, traced once when the host decodes the file;
  layout reads that outline, never pixels ([LANGUAGE](LANGUAGE.md#text-wrap)).
- **A binary `+` or `-` needs spaces around it**; a leading one is a sign
  ([FRONTEND](FRONTEND.md#values)).

### Accepted deviations

Deviations from the language design, kept as built:

- `\blankline` stays, the one spelling of an authored empty paragraph
  ([EDITING](EDITING.md#empty-paragraphs), [LANGUAGE](LANGUAGE.md#prose-and-formatting)).
- `scoring` stays, an engine setting the language does not name
  ([TEXT_COMPOSITION](TEXT_COMPOSITION.md#scoring)).

### Simplifications

Decided by the maintainer as the best design irrespective of the work:

- Fit-first is the paragraph search's one ranking: overflow before score, with no score-only
  selection ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#overflow-first-selection)).
- `composer` is one composition field: the publishing graph reads it through the one composition
  parse, with no parse of its own.
- The rebuilt workspace has one contextual composition form per owner, and one frame create with
  an optional id beside one Delete action ([EDITOR_APP](EDITOR_APP.md)).

## Deferred designs

Each design below extends the one page, paginate, story and frame model and is absent from the
language, with no dormant syntax or option; when built, each needs its editor access, example and
walkthrough, and its rule moves to its contract. LANGUAGE marks these constructs not implemented
and the maintainer deferred them; every other item LANGUAGE marks not implemented is current work in
[STATUS](STATUS.md).

| Construct | Design | Until then |
| --- | --- | --- |
| Running heads in a text owner's own text | [Layout-dependent fields](#layout-dependent-fields-in-body-text) | Refused, located; in repeated text they work ([LANGUAGE](LANGUAGE.md#link-ref)) |
| Citations, bibliography, index and glossary | [Citations](#citations-and-bibliography) | The names `cite`, `bibliography`, `index` and `glossary` are reserved only ([SCRIPTING](SCRIPTING.md#commands)) |
| Conformance claims for tagged output | [Conformance](#tagged-output-conformance) | The tagged profile exists; no standard is claimed |
| Input bounds, documentation strings, record and repeated Content inputs | [Signatures](#richer-command-signatures) | No spelling; LANGUAGE's own input types are not this item |
| Ratio, Relative or em in geometry | [Geometry](#contextual-geometry) | Refused ([VALUE_MATRIX](VALUE_MATRIX.md)) |
| `mask-mode: luminance` | [Compositing](#further-compositing) | An unknown option |
| PSD and AI placement | [Formats](#psd-and-ai-placement) | Refused at the image, naming the formats admitted |
| The AMS symbols (amssymb) | [Maths](#the-ams-symbols-in-maths) | Refused at the maths, located (3150) |

**Order.** An item starts only after what it depends on: richer signatures, then extension utilities,
then document inputs and automation scripts; conformance, citations and layout-dependent fields need
nothing unbuilt; network packages follow richer signatures; the stable SDK follows a settled editor
protocol; page and frame assistance follows the history rules of Fit and Extend. The output and
workspace designs follow with their own dependencies, and PDF/X-1a comes last.

### Layout-dependent fields in body text

**Design:** running heads in a text owner's own text resolve by the bounded recomposition page
references use (`page_references_settle`): a deterministic comparison, a width change that alters
pagination counting as one iteration, and a document built to oscillate reporting nonconvergence and
blocking output rather than guessing. Callbacks never query final layout. **Initial use:** a running
head in a chapter's opening paragraph. **Owner:** `src/semantic_index.c`,
`app/publication_compile.c`. **Acceptance:** convergence within the bound on the report; output
independent of edit history; sizing and final passes agree.

### Citations and bibliography

**Design:** citation keys use the semantic index's identities and references, resolved before
layout, with bibliography data as a declared resource pinned by digest. No network lookup, and no Lua
callback owns the sort. **Initial use:** numbered references in an article from a declared data file.
**Owner:** `src/semantic_index.c`, `src/library.c`. **Acceptance:** an unknown key shows `?` and
blocks output; a changed data file refuses at its pin; Rename updates citations atomically; generated
entries are read-only.

### Tagged output conformance

The [tagged PDF profile](OUTPUT.md#tagged-pdf-profile) exists. **Design:** conformance is its own
acceptance work, and no standard is claimed until it is done. **Owner:** `src/text_svg_pdf.c`,
`app/native_scene_output.c`. **Acceptance:** a named validator passes for a named standard; `\contents`
entries link to their headings; glyph geometry is byte-unchanged.

### Extension utilities, data-driven publishing and caching

**Depends on:** a measured need and [richer signatures](#richer-command-signatures). **Design:** each
utility is a small native helper with a typed schema, each cache keyed on exact inputs, with no shared
VM state. Commands read the project's read-only data files (JSON, CSV, XML, text), each a declared
dependency pinned by digest. **Initial use:** a price list from a declared CSV file. **Owner:**
`src/luajit.c`, `src/document_evaluate.c`. **Acceptance:** generated text stays literal; a cache-off
run is byte-equal; a named measurement justifies each cache.

### Richer command signatures

**Design:** record inputs, repeated Content inputs, Content defaults, input bounds, documentation
strings and broader inline and block contracts land only with a named consumer, as data in
`\command`. LANGUAGE's own input types belong to LANGUAGE, not this item. **Initial use:** a note
command with a repeated Content input. **Owner:** command schemas
([SCRIPTING](SCRIPTING.md#commands)). **Acceptance:** completion and non-executing inspection see the
shape; binding refuses before the callback, naming the field; omitted Content stays unevaluated.

### Contextual geometry

**Design:** define a basis and reject cycles before admitting Ratio, Relative or em in frame and
object geometry; a Symbol never becomes an implicit lookup. **Initial use:** a frame `50%` of its
page's width. **Owner:** quantity resolution ([VALUE_MATRIX](VALUE_MATRIX.md)). **Acceptance:**
matrix rows prove basis and refusal per property; a cycle is a located diagnostic; layout rounding
stays deterministic; Fit and planners write exact values or refuse.

### Continuous page and frame assistance

**Design:** Fit and Extend stay explicit actions; automatic invocation, if added, is a separately
documented workspace preference writing the same plans. Cleanup removes only objects provably
written by a helper and still unedited, and otherwise refuses. Rendering, Open, export, recovery,
Undo and Redo never invoke it. **Initial use:** keep a finite article's frame fitted while typing.
**Owner:** `app/frame_fit.c`, `app/editor_session_objects.c`. **Acceptance:** every write is one Undo step
with exact unrelated bytes; standalone output is identical with the preference on or off; stale
measurement refuses.

### Network packages and registered dispatch

**Depends on:** [richer signatures](#richer-command-signatures). **Design:** a package is a library
with a pinned identity fetched outside composition; configure, Open and compile never touch a
network. Dispatch between registered commands stays within a declared library and each VM stays per
call. **Initial use:** one house-style package shared across repositories; a library command calling
its own helper command. **Owner:** `apps/editor/host/project.mjs`, `src/library.c`, `src/luajit.c`.
**Acceptance:** offline compile from the digest-pinned closure; a changed digest refuses; dispatch is
bounded and reports its own provenance.

### Proportionate publication

Current work, not deferred ([STATUS](STATUS.md) "Next task"). **Design:** after an edit, each
stage's cost follows what changed: sizing shares production's layout when last counts are rejected,
with refusals identical; a proof earlier than capture lets unchanged pages skip reflow output and
capture; a placement-changing edit repaints and reparses only the pages it changes; non-visible
pages install lazily, only under a separately designed authority rule. What
[PUBLISHING](PUBLISHING.md#proportionate-updates) states as built stays; not built:

- *An edit as a range of paragraphs* is taken where the range keeps its lines
  ([PUBLISHING](PUBLISHING.md#the-paragraph-local-edit)); with exact pages the composer, the line
  proof, display and geometry, page semantics and the sections take it up to the last exact page,
  so a range that moves later lines leaves the later pages pending.
- *Visible pages first* stops a publication at the viewport's, the edit's and the caret's page and
  completes the rest when the session is quiet ([PUBLISHING](PUBLISHING.md#pending-pages)). Not
  built: composition stopped with the display rather than kept whole; a completion batch given up
  for input rather than finished before it.
- *A key after a stopped capture* reads the story's last whole capture, since the stopped one holds
  no records past its stop ([PUBLISHING](PUBLISHING.md#pending-pages)). Once a key has moved the
  later pages, that whole capture differs from the next key's in the typed paragraph's lines, so the
  paragraph-local proof refuses it and every page before the edit has its display made and signed
  again: in 100 pages, a letter on page 49 after such a key takes 155 M against 124 M with every page
  exact, and 121 M before it. The design taken: a capture reads the stopped result for its exact
  pages and the whole one past its stop, in every stage that reads the last capture, each equal to
  the full build under verify.
- *Mark units.* Kind 5, one per page with marks: each problem's code, severity, page-relative box
  and source range relative to the page. Marks grant no authority.
- *Whole-story stages:* [a letter's cost free of the document's length](#a-letters-cost-free-of-the-documents-length).

**Owner:**
`app/publication_compile.c`, `app/native_publication.c`, `app/native_publication_output.c`,
`app/native_snapshot.js`. **Acceptance:**
the [visual-first targets](EDITOR_PERFORMANCE.md#visual-first-endpoint-definitions) on the frozen
fixtures, with cold equality kept.

### A letter's cost free of the document's length

A letter that keeps its lines is proved to change one paragraph and one page
([PUBLISHING](PUBLISHING.md#the-paragraph-local-edit)), but each stage then makes its tables for the
whole story again. At 256 pages with two in view, one letter takes the native worker 366 M
instructions and about 180 ms, and allocates 223 MB; at 16 pages 31 M, 9 ms and 19 MB. The growth is
about a hundred loops, the largest a twentieth of it, so it is the tables that must go. The
[targets](EDITOR_PERFORMANCE.md#responsiveness) are in time on the screen; these figures are the
worker's processor time alone.

**Design:** two persistent sequences replace the story-wide arrays. An edit makes new leaves for what
it changed and the path above them; the rest is the last publication's, shared. A node is never
written once published and points to no request, graph or realization: readers are given those.

- *Paragraphs.* An entry per paragraph refers to its records of each stage, numbered from the
  paragraph's own start, as most stages keep them already. A node sums its entries' bytes, items,
  glyphs, clusters and lines, so a record's number in the story is the sums before it plus its own.
  It also sums what is asked of the whole story: whether it holds maths, a decoration, a soft hyphen,
  a reference, or text needing a release family.
- *Pages.* An entry per page has its state (exact, pending with paint, or blank); its *placement*,
  always this revision's: lines, frames and boxes; its *records*, absent while pending: display,
  regions, cells and signatures; and its *shown units*, which a pending page has from an earlier
  publication. Nodes sum placed lines and held records apart.
- `src/blocks.h` is such a sequence, used by the syntax tree. It sums three numbers and needs more.

**Steps.** Each lands alone, equal to the full recomputation, and makes a letter cheaper by itself.
A letter is one at the end of numbered prose, counted in the worker's instructions; the prose's
paginate writes a 0.75in margin, so that its pages hold what they did before the default became
1in (at 1in, each paragraph takes a third line and 256 pages become 384). A step's growth
is what of a letter at 256 pages grows with the document's length, from a profile of 14 letters at
16 and 256 pages after step 2: about 311 M of 324 M. A step that has landed shows what a letter
measured at 16, 100 and 256 pages before and after it.

| Step | Growth at 256 pages | Measured | Main risk |
| --- | --- | --- | --- |
| 1. The place a source position has in the text is read from the end, past every paragraph whose reach rules it out, not from every mapping (`litryn_text_source_position`) | — | Landed: 31.0, 182.9 and 366.4 to 29.1, 170.8 and 335.7 M (−6, −7 and −8 %) | mappings out of source order: held to the reading of every mapping in `test_text_itemize.c` |
| 2. The loops of the line composer's results that read every paragraph or line: composition, justification, scaling, tracking, protrusion | 28.6 M left, about 13 M of it the copies that stay | Landed: 29.1, 138.2 and 335.7 to 28.4, 133.8 and 324.4 M (−2, −3 and −3 %) | a check narrowed past a line it must read |
| 3. The questions asked of the whole document's fonts and maths, answered once for what they depend on; then shaping, itemization, breaks, hyphenation and realized text | 57 M (17 %): the font questions 20, shaping 18, the layout's own loops 8, analysis 5, hyphenation 4 | In part, the font questions: 29.1, 138.5 and 336.2 to 27.3, 126.3 and 304.8 M (−6, −9 and −9 %) | an answer kept past a change to a font or a maths construct: held to the whole document's under verification, and in `test_editor_session_typography.c` |
| 4. After exact pages land: the page sequence, under the reply's directory and the units kept between replies | 90 M (28 %): serialization 48, the sections reply 42; in 100 pages a letter mid-text also makes again the released units of the pages it is asked for, 12 M, which a unit still held would not need | — | a page's state changes while its records do not |
| 5. Line and glyph geometry, flow and display | 56 M (17 %): flow 16, line geometry 15, glyph geometry 15, display 6 | Stopped at 17 M: 27.3, 126.3 and 304.8 to 26.5, 119.8 and 287.8 M (−3, −5 and −6 %); a letter that wraps a line at the end, 426.4 to 311.4 M | a number left absolute is wrong only after an edit before it |
| 6. The scene, and the capture's own tables | 25 M (8 %) | — | paint order |
| 7. Regions, cells, targets and semantic lists | 43 M (13 %): edit capture 15, visual targets 12, inspection bands 9, page semantics 8 | Landed with the edit capture's word edges read for the edited paragraphs alone (about 8 M): 26.5, 119.8 and 287.7 to 26.0, 115.2 and 267.7 M (−2, −4 and −7 %) before them | records that name each other across paragraphs: a note and its mark, a link over two |

The rest, about 20 M, is the preview graph (12 M) and loops too small to list. The order is 3, 5
and 7; 4 follows exact pages.

**Step 5 stops at 17 M of its 56.** The flow reads its frames once, line geometry asks a font's
metrics once for a run of the same identity and takes a kept paragraph's records from the last
layout, its fragments no longer repeating their runs' identity, and glyph geometry finds a frame's
columns by a chain. A letter that wraps a line at the text's end is taken by the composer, and the
pages before it copy their items part. What is left is each stage's walk over every line: glyph
geometry's check of every placed line against flow, blocks and line geometry (3 to 5 M), the flow's
placing of every paragraph (6.5 M), display capture (6.2 M), and placing lines and signing pages
(3 M). Taking them stage by stage needs a checkpoint of each walk's state at every paragraph and a
proof that the frames are unchanged, for about 2 % of a letter each: work the paragraph and page
sequences replace, so they are left for them.

**Step 7 has landed.** Inspection checks a cluster's line against its own page's clusters, not an array
over the document's; every table keyed by a locator token or a face and glyph places its keys by the
folded product, where the low bits sent every page's keys to the same few places; a story with no
table or figure reads none of its paragraphs for their first lines; and page semantics sorts line
starts only when they are out of order; the edit capture reads word and sentence edges only for
the paragraphs its new cells stand in. Left to the sequences: the labels' and semantic lists' walks
over every paragraph, the visual targets' walk over every target, and the copies the page sequences
replace.

**A story with footnotes is the next work.** A letter in such a story is taken as its paragraph's
since the paragraph-local proof admits notes: the marks are spans the edit moves, a footnote body of
an earlier mark is a later paragraph whose source does not move, and a page holding such bodies is
proved line by line. The composer places the paragraphs after it as they were when the notes'
bodies set the lines they did. Yet in 16 pages with a note every third paragraph, "and the " typed a
letter at a time in the middle takes 213 M a letter (223 M before the composer took it) where a story
without notes takes 32 M, since the stages after it still refuse a story with notes and make it again
whole: realization (a note's mark, its call and its area's box are not plain, and its splice moves
every later supplier's source alike, 24 M), the evaluated view, the editing targets and cells (56 M,
most of it assembling every page's cells), the pages' items and the display, which matches no page
holding bodies of earlier marks, their logical places having moved; the display's paragraph-local
statement is not given for such a story, whose taking pages whole at their index paints them again.
Each is taken in that order, each equal to the full build under verify. Apart from these, the units
made again for the pieces the reply asks for take 56 M (the sending pages step).

**Step 2 keeps copied arrays.** Of a letter's growth in the line composer's stages at 256 pages,
copying kept paragraphs' records and moving their numbers is about 13 M instructions, 4 % of the
letter; loops that read every paragraph or line are the rest, which a sequence would not remove by
itself. A sequence would save at most the copies and change every reader that indexes lines, so
the arrays stay, copied with their tail moved, and step 2 removes the loops: the fast search's
check of its spaces reads its own paragraph's lines, and a lazy search measures a paragraph's runs
when it comes to them, their distances counted from the paragraph's start. The loops left are
each small and are not pursued: the optimizer's renumbering in its build (2.8 M at 256 pages),
the check of kept paragraphs' bases and lines (2.9 M), restoring kept plans (1.7 M), protrusion
(1.7 M), expansion's line bodies (1.4 M), the spacing view (1.2 M) and tracking (1.1 M); about
8 M of them could go.

**Memory at 256 pages:** the session holds 678 MB idle, and a letter's peak is 85 MB above that. The
records are most of it and stay as they are. The nodes add about 2 MB. A letter's allocation and peak
should fall to a few megabytes, which the [capacity requirement](EDITOR_PERFORMANCE.md#capacity) asks
of every edit; the last whole publication, kept beside a stopped one, goes with step 4.

**A step is stopped, and the plan reconsidered before the next,** when it gives less than half its
share; when idle memory at 256 pages rises by more than 2 %, or compiling takes more than 1 % longer;
when a key at 16 pages is dearer; or when an oracle would have to be weakened.

**Objections, and what they changed:**

- *A pending page is placed but shows another publication's paint.* The entry has the parts and the
  state above, and two entries are compared by the state too.
- *The number of a region or cell depends on which pages are exact.* Placed and held sums are apart,
  and a held number never passes between publications without its page.
- *A page's lines are not one range: columns, notes, repeated rows.* The entry lists its line ranges,
  each from the page's first line, with notes counted by a sum of their own. A letter changes none. A
  line added moves later pages in any case; in a table it also changes the pages repeating its rows.
- *Reading order is a rank over the whole story.* It becomes a rank in the page plus a sum.
- *A page reads past its own lines: its first line's signature takes the end of the paragraph before.*
  The proof names the page after a changed paragraph's last one too, and its lines are proved against
  their old places.
- *A shared node proves equality, an unshared one nothing.* The reply compares the contents of every
  entry that differs.
- *A completion writes in place today.* It makes new entries and a new root; the old root stays until
  the page has installed the new one, and a cancelled completion drops its own. A pending entry refers
  to the last records its page had, which only matching may read.
- *Exact pages stop records, not composition.* Accepted: a key that adds a page still places every
  later one, about 3 M instructions a page, and no step here shortens that: that is
  [its own design](#the-page-in-view-before-the-rest-is-placed). Nor does any shorten a key in one very
  long paragraph, which is the line composer's.
- *The costliest readers should come last, and PDF and facts need no sequence.* The order above; those
  two read every page and get an iterator.

**Acceptance:** per step, records visited for a letter equal at two document lengths in a permanent
test; every sequence equal to the cold build's, record by record, under verify and over the edit
sweep, with pending pages before, between and after exact ones, through a completion and a cancelled
one; each allocation failing in turn while nodes are shared with the publication on screen.

### The page in view before the rest is placed

A key that adds a line or a page moves every later page. With exact pages the later ones' records are
left out, but the whole text is still composed and placed before the answer: about 3 M instructions a
page, so some 0.7 G at 256 pages, felt as a stop each time a page fills.

**Design:** place up to the page in view, answer, then place the rest. A page not yet reached has a
state of its own, *not placed*: pending promises a page's exact number and lines, which this cannot.
Until the rest is placed, the last publication's page count and later pages stay, marked so, and the
scroll height does not jump. Such a page grants no edit; Show on Page and page numbers wait for it. A
completion continues the placement before the records, and output and Find wait for both.

**Where the page in view reads later ones, everything is placed first,** decided from the document and
counted: `\page-count`; a reference to a later page, with `\contents` before the text; endnotes; a
balanced last frame; a note's mark that moved; a story placed by the page count; sides under a
binding; a later story that raises an earlier one's stop; a page ending inside a chain of
`keep-with-next` or a table. Text that moves under the caret afterwards is worse than a later answer.

**Owner:** `src/text_layout.c`, `app/native_publication_flow.c`, with the page table and sections.
**Acceptance:** every page shown early equals the whole placement's page or was marked as not final,
over every example and the edit sweep; the key's work for a page in view equal at two document
lengths.

### Further compositing

**Design:** `mask-mode: luminance` beside `mask:`, luminance defined over sRGB-encoded values as PDF
`/S /Luminosity` and SVG masks define it. Photo adjustments are not language
([LANGUAGE §10](LANGUAGE.md#10-language-versus-gui)): the editor captures an adjusted photo as a new
image. No effect is approximated or omitted at export; a filter with no exact PDF form needs a stated
rasterization profile first. **Initial use:** a photograph masked by its own luminance. **Owner:**
`src/text_svg.c`, `src/text_svg_pdf.c`, `app/native_scene_effects.c`, `src/publishing.c`.
**Acceptance:** PDF and SVG render the
same exact formula against an independent pixel oracle; neutral documents keep their bytes.

### Editor workspace: snapping and a starting view

**Design:** dragging or resizing an object or frame snaps, exactly, to page edges, margins, column
edges and gutters and to other objects' edges and centres, with a visible guide and a toggle; the
snapped position is written as the same exact source lengths a typed value gives, never a rounded
screen coordinate. The editor opens on a view listing recent documents and the example gallery, and
returns to it from any document. **Owner:** `apps/editor`. **Acceptance:** a browser journey that
drags to each target and reads the written source; the starting view by the walkthrough's first
step.

Pages' thumbnails greek each page's text from the paint the preview holds. A raster thumbnail, the
page's own pixels at that size, is a possible later choice, not a commitment: it would cost a page's
paint per row drawn.

### Typing in a header or footer on the page

**Design:** as in Word, a double-click on a header or footer puts the caret in that page's copy and
dims the page's text; Escape or a click in the text goes back. Typing changes the one `header:` or
`footer:` value that page shows, as one Undo step, and every page showing it follows;
`\page-number` and running heads stay read-only atoms. **Owner:** `apps/editor` and the editor
session. **Until then:** the text is written in Properties › Header and footer or in Source
([STATUS](STATUS.md)).

### PSD and AI placement

**Design:** PSD and AI are proprietary; an AI file saved PDF-compatible is placed as a PDF under its
`.pdf` name. TIFF is read and is not this item ([LANGUAGE](LANGUAGE.md#image-files)). **Until then:**
each is the image path problem, naming the formats admitted.

### The AMS symbols in maths

On hold. **Design:** the symbols and commands of LaTeX's amssymb beyond the closed subset
([LANGUAGE](LANGUAGE.md#maths)). **Owner:** `src/math_parse.c`, `src/math_layout.c`. **Until then:**
a name outside the subset is refused at the maths, located (3150).

### Export downsampling of oversized images

**Design:** an export option, off by default, that resamples only images whose effective resolution
exceeds a threshold (for example above 450 ppi to 300 ppi). Placement never changes; resampled
samples go to output only, never back to the project, and a JPEG is re-encoded only when its own
resolution exceeds the threshold. **Initial use:** a 24-megapixel photo placed 5 cm wide, about
3,000 ppi in the PDF. **Owner:** `src/text_svg_pdf.c`, `app/native_scene_output.c` and the export
settings.
**Acceptance:** with the option off PDF bytes are unchanged; with it on the resampler is
deterministic on every host and checked against an independent reference.

### Reading a run of kept bytes as Latin-1

**Design:** a quick fix at problem 3380 that rewrites one run, or every run in the file, as the
UTF-8 of the same bytes read as Latin-1 or Windows-1252, one source transaction undone by one Undo;
bytes outside the run are untouched. **Owner:** the quick-fix planner and `apps/editor`.
**Until then:** a run is kept exactly, shown as one U+FFFD and a box of its bytes, and is deleted
whole ([EDITING](EDITING.md#bytes-are-authority)). **Acceptance:** the Kept bytes example mended by the
fix, its other bytes compared exactly, and Undo restoring the file's bytes.

### Print check: RGB images in a CMYK document

**Design:** where `\document(cmyk-profile:)` is set, a located warning per RGB image, naming its
colour space; nothing is converted. **Owner:** preflight warnings and File › Dependencies.
**Until then:** no warning is given.

### Reflowable HTML and EPUB 3 export

**Depends on:** LANGUAGE's figure, tag and maths semantics complete. **Design:** one source, no
second layout model: stories become HTML in reading order (headings, paragraphs, lists, tables,
figures with their alternative text, notes, links and cross-references, maths as MathML), named
styles become CSS classes, and EPUB 3 packages the same HTML. CSS is output only, never language. The
reader's browser sets the lines, so this is another rendering of the same text, never a substitute
for page output; running heads and page numbers are dropped and designed pages are left out or
included as fixed images. Not fixed-layout HTML and not a website builder. **Owner:** a writer beside
PDF and SVG reading the semantic index tagged PDF uses, the export dialog and `litryn compile
--format`. **Until then:** `--format` takes pdf, svg and facts.

### PDF/X-1a through an optional output module

After every other deferred design. **Design:** an optional output module, built and pinned like the
PNG provider, used alike by the export dialog and `litryn compile`, never by core: it converts RGB to
CMYK through the document's CMYK profile with a pinned colour engine and flattens transparency.
PDF/X-4 ([OUTPUT](OUTPUT.md)) keeps transparency live and lets the printer convert, which most
printers accept and which usually prints better, so this waits for a job that needs it.
**Until then:** no PDF/X-1a choice exists.

### Automation scripts with granted permissions

**Depends on:** [extension utilities](#extension-utilities-data-driven-publishing-and-caching) and
[richer signatures](#richer-command-signatures). **Design:** a second kind of Lua, separate from
document code, run only when the user runs it (**Run script…**, or a `litryn` run command), never on
Open, layout, export, recovery, Undo or Redo. It changes the document only through the editor's edit
operations, so each run is one Undo step of ordinary source and project-file changes, and the result
compiles alike without the script. It has no permission by default; the user grants reading or
writing named folders and reaching named hosts, by CLI flags or a dialog remembered per project.
Document code keeps its isolation whatever a script was granted. **Initial use:** fetch prices into a
project data file a catalogue reads; batch-place a folder of images. **Owner:**
`app/editor_session.c`, the project host and `litryn`.

### Document inputs and batch rendering

**Depends on:** [extension utilities](#extension-utilities-data-driven-publishing-and-caching) and
[richer signatures](#richer-command-signatures). **Design:** a document declares typed inputs with
defaults, in the inputs grammar `\artwork` and `\command` use, and reads them by name as values. A
compile sets them, the SDK passes them, and a batch run renders one output per row of a declared data
file. Inputs are values, never markup or code; with none given the defaults render, so the document
opens and edits as any other. The editor shows the inputs as fields and previews any row. **Initial
use:** a certificate or personalised letter rendered for every row. **Until then:** a document has
no inputs and `litryn compile` renders one document as written.

### A stable rendering SDK

**Depends on:** a settled editor protocol. **Design:** the experimental SDK
([PUBLISHING_SDK](PUBLISHING_SDK.md)) becomes a versioned public package (native and WebAssembly)
whose operations are a contract: open a project, set [inputs](#document-inputs-and-batch-rendering),
compose, export PDF or SVG, read problems. Its wire stays private; a version changes only with a
documented migration of the API, never of documents. The package drives the same native session the
editor and `litryn compile` use: no second document model, composer or editing route. **Until
then:** the SDK is experimental, version 1, and its protocol is not a public contract.

## Out of scope

Unrestricted layout scripting, arbitrary generated-content inverse editing, a broad CSS-style
selector system, shared mutable VM semantics, implicit string-to-markup evaluation, arbitrary
filesystem `require` and macro frameworks. Reconsidering any needs a separate design that preserves
Litryn's stated ownership and composition guarantees.
