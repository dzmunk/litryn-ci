# Language and publishing roadmap

The maintainer's accepted decisions that still constrain the design, each with its reason, and the
designs deferred. [STATUS](STATUS.md) is the account of what works and what is next; the owning
contracts state the rules. [LANGUAGE](LANGUAGE.md) specifies the language, and the
[requirements of EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md#requirements) bind every change.

## Accepted decisions

### Native vocabulary

Common document concepts (headings, quotes, lists, links, references, contents, literal text,
figures, tables, notes, equations, fields and text atoms) are reserved commands of the fixed
catalogue (`src/command_names.c`), not a declarative prelude: a prelude would add setup to every new
document and still need native layout owners. A reserved name cannot be declared; generated parts
(numbers, markers, reference text) are read-only. Forms: [LANGUAGE §3](LANGUAGE.md#3-the-vocabulary).

### Command attachment

An option list touches the name. A braced body may follow the name or options across spaces,
tabs and one physical line ending. This lets a long declaration put its opening brace on the
next line. A blank line separates paragraphs and a comment ends attachment. Literal groups
still touch the name or options. These rules apply before command lookup, so an unknown name
keeps the same source boundaries ([FRONTEND](FRONTEND.md#commands-and-attachment)).

### Comments

In code `--` opens a comment anywhere on a line; in text only as the first text of a physical line,
followed by a space, tab, line ending or end of input, so prose dashes stay prose. Comments are line
comments only: there is no long comment, and `--[[` opens a line comment in code and is prose in
text. The token ledger stays context-free ([FRONTEND](FRONTEND.md#comments-and-lua),
[LANGUAGE §2](LANGUAGE.md#2-syntax-in-one-screen)).

### Literal groups

Literal text is a long-bracket group, `[[…]]` or `[=[…]=]` at any level, recognised wherever a
braced Content argument may attach and as a value, whatever is declared. One form serves every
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

### Commands read the source in one place

The engine alone decides what a command does to the source: which rows, cells, items or paragraphs a
selection reaches, whether the change is allowed, and the bytes it writes. The browser sends the
command and shows the answer. Where the browser still reads the source itself for a command (rows
and columns of a table, the kind of a paragraph, links), the command moves to `src/edit_general*.c`
and its reader is deleted in the same change. Every command is tested alike: each legal spelling of
what it acts on, comments, literal groups and a damaged neighbour; every byte outside the change as
it was; one Undo and one Redo; and a refusal that changes nothing.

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

### Decided changes not made yet

The maintainer decided these changes of the language. They follow the performance steps of
[one incremental design](#one-incremental-design), each with its contract, the editor, an example and
the walkthrough. A changed name leaves no alias.

- **`\align(center){…}`** is `\block(align: center){…}`: that one setting and no other, as `\color`
  is to `\format`. Paragraphs get no other short form. The editor's alignment buttons write it where
  alignment is the only setting, and add `align:` to a `\block` that is already there.
- **`left` and `right`**, the physical sides whatever the writing direction, are taken wherever
  `align` is: by text, figures, tables, equations, pictures and tab stops. `start` and `end` stay as
  they are, and `start` stays the default.
- **`align` in a style** for tables, figures and equations says what it says on the element: where
  it stands.
- **`\table` takes `column-align`**, one value for each column or one alone, as `column-widths` does.
- **A table that fits in a column stays whole**; `\table(keep-together: false)` lets it split. One too
  tall for a column splits as now, with at least two body rows on each side. Where that cannot be,
  with fewer than four body rows or rows so tall that two do not fit in a column, it splits after
  the last row that fits, and no problem is told. `keep-together` is taken by the table, by its
  style and by a `\block` round it: today the table refuses it and the other two do nothing.
- **`\table` takes `space-before` and `space-after`** as a `\block` does, in its style too, where
  `space-before` does nothing today.
- **`\image` in text takes a share of its column**, `width: 50%`, as `\table` does.
- **`\image` takes `alt`** inside a `\group` that crops it in running text too, as on a page.
- **A frame's `gutter`** is 4mm unless written, as a paginate's, and its `inset` takes edges.
- **`none` switches off** whatever takes a line, an artwork or a choice: `underline`, `overline`,
  `strike`, `decorations`, `caps` (in place of `default`), `span` and `split`. An option of true or
  false keeps `false`.
- **Names.** `\document`'s `paper:` becomes `paper-color:`; the colour `paper` stays. `figures:` and
  `figure-spacing:` become `digits:` and `digit-spacing:`, and `\space(figure)` becomes
  `\space(digit)`, with the editor's labels. `indent-after:` becomes `indent-next:`.
  `hyphenate-before:` and `hyphenate-after:` become `hyphenate-min-before:` and
  `hyphenate-min-after:`.

### Accepted deviations

Deviations from the language design, kept as built:

- `\blankline` stays, the one spelling of an authored empty paragraph
  ([EDITING](EDITING.md#empty-paragraphs), [LANGUAGE](LANGUAGE.md#prose-and-formatting)).
- `scoring` stays, the option that sets the two penalties a paragraph's lines are chosen by
  ([LANGUAGE](LANGUAGE.md#properties), [TEXT_COMPOSITION](TEXT_COMPOSITION.md#scoring)).

### Simplifications

Decided by the maintainer as the best design irrespective of the work:

- Fit-first is the paragraph search's one ranking: overflow before score, with no score-only
  selection ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#overflow-first-selection)).
- `composer` is one composition field: the publishing graph reads it through the one composition
  parse, with no parse of its own.
- The rebuilt workspace has one contextual composition form per owner, and one frame create with
  an optional id ([EDITOR_APP](EDITOR_APP.md)).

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
  proof, display and geometry, the captures and the sections take it up to the last exact page,
  so a range that moves later lines leaves the later pages pending.
- *Visible pages first* stops a publication at the viewport's, the edit's and the caret's page and
  completes the rest when the session is quiet ([PUBLISHING](PUBLISHING.md#pending-pages)). Not
  built: composition stopped with the display rather than kept whole; a completion batch given up
  for input rather than finished before it.
- *Mark units.* Kind 5, one per page with marks: each problem's code, severity, page-relative box
  and source range relative to the page. Marks grant no authority.
- *Whole-story stages:* [one incremental design](#one-incremental-design).

**Owner:**
`app/publication_compile.c`, `app/native_publication.c`, `app/native_publication_output.c`,
`app/native_snapshot.js`. **Acceptance:**
the [visual-first targets](EDITOR_PERFORMANCE.md#visual-first-endpoint-definitions) on the frozen
fixtures, with cold equality kept.

### One incremental design

A letter's cost must follow the edit and what truly reads it, for every construct. Realization
and the evaluated view use the driver (`src/chunk_driver.h`,
[PUBLISHING](PUBLISHING.md#realization-by-chunk)). The steps below identify readers that still
match records or walk unchanged ranges. Finish through step 8 before resuming the workspace rebuild.

**Work order**

What is open is taken in this order: one sequence of paragraphs (step 8); what then still grows
with length, with the open points of steps 2–7; memory (step 9).

Within that order work on one stage at a time. A later stage can start when its real
inputs exist. Supply a missing input at its owner. Never bridge the gap with a second
search or temporary cache. Among ready tasks choose by measured cost and the
[four browser measurements](EDITOR_PERFORMANCE.md#typing-latency). Keep unfinished
stages open. Apply step 8 at each handoff and audit the whole chain at the end.

A stage is complete when all of the following hold.

- The driver names no stage or document feature, and the stage has no reuse rule of its own.
- Its real consumer takes the shared result, including unchanged ranges, changed
  boundaries and any moved bases. If the consumer lacks an input, supply it at its
  owner and remove the local search. Keep checks of validity and edit authority.
- Every supported case matches independent full recomputation, including disjoint
  edits, failed preparation, retry and undo. Exercise allocation and capacity limits.
- Work on unchanged data meets the [counted limits](EDITOR_PERFORMANCE.md#incremental-work-at-semantic-boundaries)
  in each field at all sizes. Explain genuine dependencies with tests. An exception
  still owned by this stage keeps it open.
- Steady instruction counts for fixed local work are flat at **all three** sizes for
  prose and notes. Include calls to shared helpers, copies and uncounted work.
  Isolate and test any growth due to persistent index depth or changed dependencies.
  Unexplained growth keeps the stage open even when the counted fields pass.
- Record the result in the owning contract and the next open stage in STATUS.
  Run the [release checks](VALIDATION.md) before publishing.

Keep the same workload through every handoff. Include typing with pages pending and
exact, splits and joins across changed region and note placements, long words and
paragraphs, and Replace All across normalization boundaries. Check the composer's
failed passes separately from shaping and inspection. Projection must carry all
ordered matches. Source widget storage belongs to step 10. Before workspace work,
check absolute work, memory and all four browser targets with the completion schedule
unchanged.

**Growing walks for a prose letter**

The counts are the five fields added within each growing row at 264 pages, viewport
publication. They describe the work to remove, with no weighting for the cost of a record.
The realization, the evaluated view, the editing targets and the paragraphs placed are flat
on this input, for Enter and Backspace as for a letter. The graph makes one text item for
the letter, but the number of records visited grows. The frame flow still makes one record
a column. Semantic entries still grow for notes, lists and contents.

| Step | Reader | Records | End state |
| --- | --- | ---: | --- |
| 2 | Graph | 100 | Bound visits to records outside the edit, including paths through the index. |
| 5 | Glyph geometry | 325 | Carry unchanged ranges of pages with their line numbering. |
| 5 | Display | 681 | Skip unchanged stretches of the page and line directories. |
| 7 | Packet | 315 | Take whole ranges of unchanged packet units at once. |
| 7 | HTML | 903 | Carry unchanged runs of directory segments and target blocks without visiting each one. |

**How to choose and accept a change**

For each performance change record before and after instruction counts for the affected
functions in the commit, with the build, fixtures, positions and scope. Use steady Callgrind
counts (three edits less one, divided by two) for a letter at each size, split and join near
the start, and `tests/counted_work.txt` for every stage. Report prose and notes separately.
Read exclusive costs and direct caller edges for shared helpers such as
`litryn_vector_append`. Attribute each edge to the reader requesting the work.
Inclusive totals contain descendants. Never add nested totals, or charge a copy again
at its caller. Check the whole profile for work moved across a boundary.
Aim for Enter at most 1.5 times the letter at the same size and scope. Check absolute work
as well as the ratio. A flat count for an owner requires every measured field to meet the
counted-work test, including the middle size. Raw numbers of exception rows alone do not
measure cost or progress when coverage changes. Browser timings on both routes remain the
[acceptance tests](EDITOR_PERFORMANCE.md#typing-latency).

**Design.** One model replaces the patches; each stage keeps its full computation as the oracle.

- *Chunks.* Every stage's output is a sequence of chunks, each a paragraph of a story's flow (a
  note's body and a cell's paragraph are paragraphs of their own). A chunk's records are
  immutable, reference-counted and shared by every publication that has them.
- *Pages are views.* A page owns no line, glyph, box, target or semantic record. It is a short
  list of views: a paragraph chunk, the range of its lines the page holds and where they stand
  on the page, with the page's own geometry, generated content and number. Every record of a line
  is its paragraph's, relative to the paragraph's first line, so the page a line falls on is
  never part of it. An edit that changes a paragraph's line count moves lines across every later
  page break: each later page is decided again from the paragraphs' held line extents (a
  descent of the sums with the keeps, widows and orphans at the break), its views written again
  and no record made, and placing stops as soon as a page starts where it did. Records that
  are a page's alone (its frames, generated content, running heads, page number) are made again
  only when what they read changed.
- *Relative numbers.* No record holds an absolute number. Source positions count from the chunk's
  own base, so a note's body, wherever it is collected, keeps its source when an edit before it
  moves its mark. Logical
  offsets, items, mappings, occurrences, glyphs, clusters, lines and targets count from the
  chunk's start; page geometry from its page, as it already does. An absolute number is its
  chunk's base plus its own. The story's text is its chunks' bytes, never one copied buffer.
- *Descriptors.* Each stage has one descriptor per chunk: the chunk, its counts, and its bases in
  every space, the absolute numbers of its first records. Bases are derived, never stored in a
  record: logical, item, glyph and line bases are the counts before the chunk, summed again from
  the edit on; a source base is the modular sum of the distances from each chunk's place to the
  next one's, which turns back where collected notes begin. The descriptors are entries of the persistent `src/blocks.h`
  sequence, whose sums give the bases in logarithmic time, so a walk takes every unchanged run by
  reference and touches no untouched chunk. A chunk is known by its authored node's identity, not
  its index, so which chunks an edit replaced is read from the authored update, not proved.
- *Declared inputs.* A stage computes a chunk from what it declares it reads: the chunk's own
  node and upstream records; story values by identity (fonts, settings, typography contexts);
  prefix values, a fold over the chunks before it (note, list, heading and figure numbers, an open
  span or list, and in layout the flow cursor: region, height used, notes pending, keeps); and
  named values through a table with the readers of each name (a label's number or page,
  `\page-count`, contents entries). A page reads its lines' identities, its entry state and the
  named values it shows.
- *One driver.* A chunk is made again only when an input it declares changed. Past a changed
  chunk the driver compares the prefix values it hands on with the last ones and stops once they
  are equal: the composer's placing of later paragraphs as they were, now one rule for every
  stage and every construct. A footnote is then no special case: its number is a prefix value,
  its body a chunk of its own node and that number, the notes pending part of the flow cursor.
- *One oracle.* Under `LITRYN_PUBLICATION_REUSE=verify` the driver also computes every stage cold
  and compares each chunk with the stage's equality (`litryn_typesetting_equal`,
  `litryn_text_display_equal` and the rest), and each sequence's sums. A stage that reads an input
  it did not declare is found by a test that changes each kind of input in turn under verify,
  over fixtures holding notes, tables, lists, references, spans and objects.
  `LITRYN_PARAGRAPH_EDITS=full` makes every chunk dirty; `off` keeps no sequence.
- *Transactions.* A publication builds its descriptors beside the last ones and commits by
  replacing them; a failure releases what it built, unobservably.
- *One record per fact.* A fact is held once, by the stage that computes it; a later stage holds
  that stage's paragraph or page chunk by reference and records only what it adds. Bytes are
  copied only at a boundary that needs them as bytes (the reply to the browser, the inspection
  packet), and those are encoded per page from the one record. With no second copy there is no
  check that two copies agree: verify compares each stage with its cold computation instead.
  The pages' views make line data held once: a page reads its lines' records through its views.
  The three readers now share page blocks of line boxes. Glyph geometry still repeats
  line extents, advances and hangs. Display clusters embed glyph geometry clusters.
  Replace these copies with references and account separately for wire representations.
- *Bytes for what is shown.* The reply encodes the pages in view, and the pages a reader asks for,
  from their views; the rest are encoded when idle. A page whose views and own records are the
  last ones is sent as unchanged; one whose lines moved sends its views, not its lines again.
#### Implementation by responsibility

Each step keeps its cold comparison. The [counted work requirements](EDITOR_PERFORMANCE.md#incremental-work-at-semantic-boundaries)
apply to viewport and whole publications at all three sizes. A step stays open while a
reader still scans an unaffected range.

**1. Persistent sequences**

- Done for the current measures. The driver shares ranges through `src/blocks.h`.
  Seven checked sums, minimum and flag union agree with flat records across regrouped
  slices and empty intervals. `litryn.blocks` checks overflow, lifetime, failed
  allocations and locality at 1,000, 8,000 and 32,000 records. The driver tests
  exercise lookup, flags and prefix convergence with actual replacements.
- Done. Small neighbours are joined where two parts of a sequence meet
  (`LITRYN_BLOCK_JOINED`), so in however many places a text was edited, a sequence
  lies in as few pieces as its length allows.
- Done. The editing index's segments are joined where two that stand together are of one chunk and
  one shift, and small parts of a page are put together: at 264 pages a letter after 480 others
  costs 14.3 million instructions with every page complete, where it cost 18.6.
- Open. Shaping, the composer and the inspection's segments keep lists of pieces of their own that
  nothing joins: the `worn-letter` rows of the counted work.
- Keep. Each new summary needs an associative fold, an identity and an independent
  flat comparison. Reopen this step if a reader exposes a missing measure.

**2. Graph, realization and evaluated view**

- Done. The [graph](PUBLISHING.md#the-graphs-text-chunks) follows the authored
  changes for each text. The [realization](PUBLISHING.md#realization-by-chunk) reads changes
  since its last successful publication. The view shares sealed text and its sequence of chunks.
- Done. A [graph stands](PUBLISHING.md#the-graphs-text-chunks) until an answer its declarations
  asked for changes. The publication that completes the other pages shares the graph of the one
  that showed the edit. A mistake, a missing file and what was left out for it are rows like the
  others. A question asks only what its answer hangs on. A node whose bytes an edit left alone
  [keeps its handle](PUBLISHING.md#node-handles) when its paragraph is split, joined or put in
  another command. Million instructions at 264 pages (256 in `overset`), every page complete:

  | Edit | Graph, before | now | Whole edit, before | now |
  | --- | ---: | ---: | ---: | ---: |
  | A letter in `prose` | 0.8 | 0.2 | 37 | 36 |
  | A letter in `dressed` | 85 | 0.3 | 169 | 84 |
  | A letter in `shared` | 126 | 0.3 | 164 | 38 |
  | A letter in `overset` | 121 | 4.4 | 165 | 48 |
  | A letter in `book`, whose `\document` writes an option twice | 43 | 0.2 | 84 | 40 |
  | A letter in `mistakes`, a tenth of whose paragraphs have one | 94 | 0.5 | 132 | 38 |
  | An Enter in `mistakes` | 94 | 0.5 | 143 | 49 |
  | An Enter in a `\block` of `dressed` | 171 | 0.4 | 405 | 234 |
  | An Enter in a paragraph of `shared`, which shows a value | 253 | 0.4 | 301 | 47 |
- Done. Style warnings and nested setup use listed graph nodes when available.
- Done. Insertions and break changes split occurrence ranges. Page generation,
  body layout and random access share their boundaries.
  Generated page and frame locations come from the current flow.
- Done. The driver retains generated ids and labels by range. Page numbering
  follows its prefix until it agrees again. Each flow supplies exact column
  widths and rounded edges once per used side within a graph. Stories
  supply column measures for tables, splits, spans and text setup.
  Retained story keys read paper and generated body geometry by range.
  Body ranges and wrap queries share the graph's index of anchored objects.
  The graph identifies absent wrap kinds and threads without shaped frames.
  Building the anchor index and checking decorations still read unchanged objects.
  Narrow the graph's wrap summary to the pages and threads that can read each wrap.
- Done. Frame setup and the optimizer share the graph's column ranges.
  Balance, spanning bands, first baselines and retained placements use the same
  logical positions. Expanded column tests cover a side change and equal suffix.
- Done. Within the graph a flow shares paper geometry by physical side,
  including when an insertion changes the side of every later occurrence.
  Scene and display take the rounded trim from the same paper. The scene
  uses the outer bounds kept with the frame's column geometry.
- Done. The graph stores one body frame definition per used side of a flow.
  The same lookup binds written frames, generated bodies and artwork instances
  to current page and paint order. Placement and its reuse check read the same
  column inputs for spans and first baselines.
- Done. Within a graph, physical ranges own one or two page definitions.
  Generated ids and labels come from the retained numbering records.
  Artwork text and layer bindings share selector intervals and stop at
  placed text. Off-page warnings read one cycle per layer run. The editor
  uses the same lookup for the current page and frame order.
- Open first. Keep page, frame and layer geometry by range across graph updates.
  Bound explicit spanning continuations and queries for present wraps.
  Carry changes from page order to numbering without reading every range.
  A moved source span still needs its current owner and revision. Check the first
  changed page, a shifted insertion and the first equal suffix against a full graph.
- Open. A changed answer reads every declaration once, whole. A style changed or a frame dragged
  costs 124 and 86 million instructions of graph at 264 pages, and an Enter that adds a page 1 in
  `prose`, 85 in `dressed` and 129 in `shared`, whose generated pages are rows of the graph. The
  letters and Enters after it cost what the table says. Step 8 has the letter in a list or a
  `\block`. A call put into a text has every call the graph reads in the texts read again: 71 where
  every paragraph of 264 pages names a language.
- Done. A body of paragraphs (a list, a `\block`, a quote, a note, a cell) that an edit parts, joins
  or puts in another keeps the items the edit left alone: the
  [parser](FRONTEND.md#incremental-parsing) and the [lowering](FRONTEND.md#incremental-lowering)
  hand them on unread. Open: evaluating and laying out such an edit still reads the whole body.
- Done. The typography store supplies the presence of marks, nested scripts
  and paint from fresh and retained contexts. Verify checks the full fold.
- Done. [The semantic index](PUBLISHING.md#the-semantic-index-by-chunk) is made from the last one: an
  edit reads the items it replaced and numbers those a counter it moved reaches, in every graph of
  the settle passes.
- Done. A realization takes what an edit left by reference: its chunks, bytes, occurrences,
  [contexts](PUBLISHING.md#realization-by-chunk), strings, paragraph boxes, tables and gradients.
  A walk of the text goes on from a place, and stops at one, inside whatever is open there: a list
  in a list, a `\block`, the text's collected notes, a contents.
- Done. Words and the single spaces between them are one item and one mapping
  ([Itemization](TEXT_COMPOSITION.md#itemization)), so what reads a paragraph's items or mappings
  does as much for a long text as for a short one.
- Done. A [problem](PUBLISHING.md#realization-by-chunk) in a text is answered by the walk that meets
  it and held by its run, and a construct in error stands in alone.
- Done. A run holds what its calls make: an edit runs the calls of the runs it makes again.
- Open. A text where a call makes a note, or shows one written in its body, declares no chunks: name
  the note by its call. Opening a text costs a whole evaluation for each value in error it holds: go
  on from the last cut before the refusal. A gradient added walks on to the text's end while later
  ones are named by number: name a gradient by its content. After a change directly behind a closing
  brace the construct it closes is made again.
- Done. The numbers a text generates [are read as the page shows
  them](TEXT_COMPOSITION.md#generated-numbers), all but the digits the font sets otherwise than a 0
  there, which the text holds. So an edit that moves the number of every later item, heading or note
  makes only those paragraphs again whose text holds a changed digit: in Tinos, where two 1s are
  closer, three marks in a hundred. Million instructions with two pages in view, at 17, 103 and 264
  pages:

  | Edit | Before | Now |
  | --- | ---: | ---: |
  | An Enter in one long numbered list | 199, 1,368, 3,696 | 22, 72, 160 |
  | A footnote added where every third paragraph has one | 412, 1,488, 3,853 | 61, 168, 386 |
- Done. The semantic index [counts by piece](PUBLISHING.md#the-semantic-index-by-chunk) and tells a
  label where it is asked for, so an item, a note, a heading, a figure or an equation more makes its
  own piece and no later one. Realization still reads the label of every later one, once an edit,
  and passes the paragraphs it stands in. Million instructions with two pages in view, at 17, 103
  and 264 pages:

  | Edit | Before | Now |
  | --- | ---: | ---: |
  | An Enter in one long numbered list | 23.0, 73.9, 164.2 | 21.8, 63.1, 136.6 |
  | A footnote added to an item of it | 16.1, 32.9, 63.0 | 14.4, 20.0, 31.0 |
  | An Enter where the lists are nested | 19.2, 32.6, 55.2 | 19.0, 30.8, 54.0 |
  | A footnote added there | 15.4, 26.0, 46.6 | 14.8, 20.8, 31.3 |
- Open. Bound projection. Track readers of generated
  numbers, notes, heading keeps, wrappers and objects whose counts shift.
- Done. What a document asks [of its host](PUBLISHING.md#what-the-host-is-asked-for), the families it
  names, its languages and whether it has maths, Lua or code, is part of its graph and stands with
  it. Million instructions for a letter with two pages in view, at 17, 103 and 264 pages:

  | Every paragraph holds | Before | Now |
  | --- | ---: | ---: |
  | words alone | 9.0, 15.3, 26.8 | 9.0, 15.3, 26.7 |
  | a phrase in another size | 19.0, 81.1, 193.0 | 9.1, 15.7, 23.7 |
  | a phrase in another family | 20.5, 90.8, 218.0 | 9.0, 16.4, 24.4 |
  | a formula | 11.9, 32.0, 67.1 | 9.5, 17.0, 28.3 |
  | a word of `\verb` | 12.7, 37.4, 80.3 | 9.1, 14.2, 20.4 |
  | a phrase in another language | 11.1, 28.6, 56.8 | 9.1, 16.7, 25.1 |

  The last row counts what the browser asks before each composition too: with words alone that cost
  0.1, 0.4 and 1.1 and now costs nothing.

- Open. Replace whole walks for diagnostics, missing values and unlisted graph nodes with declared
  reads.

**3. Shaping, breaks and hyphenation**

- Done. A paragraph's line breaks and hyphenation are found and held by the rows of its shaping. A row
  begins where no rule reads across and no word goes on
  ([Opportunities](TEXT_COMPOSITION.md#opportunities)), so an edit in a long paragraph has only the
  rows made again analysed. The block index finds the rows that lacked a word list or patterns.
- Done. An edited paragraph keeps the rows of its text before and after the change, wherever
  that is and in either direction, across runs, styles, objects, notes and past a drop cap. Only
  the text between two certified edges is decoded, given its fonts and shaped.
- Done. Levels and scripts are analysed between the two nearest letters that settle them, in text of
  any direction and of several scripts, also within brackets.
- Done. The resumed search takes the ranges that shaping proves unchanged, including copied
  records at a row cut. It compares the rest until later comparisons cannot change the bounds.
- Done. A long paragraph's spacing certificates are results of its shaping's rows, made when a
  search first reads them. A paragraph that Enter splits or Backspace joins finds them there, so the
  driver has no function that takes rows from two earlier lists.
  A letter, split and join at the start, middle and end of the 20-page paragraph each check
  at most 2,048 clusters for spacing. Adjustable tracking uses those rows too.
  Each edit checks at most 2,048 pairs, including the joins between rows. Final policy
  verification includes restored lines. Fixed letter spacing and desired spacing are summed for the
  clusters that the search reads.
- Done. The search reads length and item values from the same key that names a paragraph's
  plan. All passes share the normalized items and compare the values at either end.
- Done. A line that hangs its edges is worked out from its two ends wherever it holds a
  ligature, a letter with its marks or text against its paragraph's direction
  ([Embedded levels](PARAGRAPH_OPTIMIZATION.md#embedded-levels)). One of them no longer makes a
  paragraph search every start again.
- Done. A paragraph with a drop cap, a styled first line, lanes or a span is searched as any other
  ([First lines](PARAGRAPH_OPTIMIZATION.md#first-lines)), and its search is kept and resumed past
  those lines.
- Done. Text composed [line by line](PARAGRAPH_OPTIMIZATION.md#line-by-line) measures the ends that
  its next line can have and none further on, and its search is kept and resumed as that of a
  paragraph composed whole is.
- Done. Where an edit changes which path is best before it, the search composes that path's kept
  breaks ([Ways](PARAGRAPH_OPTIMIZATION.md#ways)) and searches no line before its checkpoint again.
- Done. Where many paths are alike in every total, as among equal sentences, the kept search knows
  which of them any search keeps ([Least completions](PARAGRAPH_OPTIMIZATION.md#least-completions)),
  so an edit's search ends as near to it as in any text.
- Done. A pass that admits no line past a place ends there, after an edit too, whatever spacing
  takes from the lines ([Dead starts](PARAGRAPH_OPTIMIZATION.md#dead-starts)).
- Done. A line that the paragraph keeps is placed with the values its plan holds, with those after it
  in one run, and a line that the search chose with the values it was chosen by
  ([Kept lines](PARAGRAPH_OPTIMIZATION.md#kept-lines)): none is composed again to be placed. A kept
  line's records of line composition, justification, glyph scaling and letter spacing are taken by
  reference.
- Done. The text and records of a changed paragraph are compared with the earlier shaping's where both
  lie. No edit copies its paragraph's text into the signature, and one in a long styled paragraph
  signs only the parts it made again.
- Done. A styled first line is chosen from its paragraph's opening, and the end stands while the text
  that decided it does ([First lines](TYPESETTING.md#first-lines)). An edit after it is shaped as in
  any paragraph.
- Done. Discovery takes language groups from the shaping rows. The provider still sees each
  complete language span, including across rows, styles and soft hyphens.
- Done. A paragraph's commands, formulas and scripts are restart points of the parser
  ([Incremental parsing](FRONTEND.md#incremental-parsing)), in the body of a quote, a heading, a
  caption, a link or a `\format` as in the text itself, and the authored model holds a long
  paragraph's children as it holds those of a body
  ([Incremental lowering](FRONTEND.md#incremental-lowering)). So an edit in a long styled paragraph,
  in a mark round all of it too, reads and lowers the words and the command beside it.
- Done. The text of a long styled paragraph is realized in parts, in a table's cell, a caption, an
  item or a note too, and in a `\format` or a mark round all of it
  ([Realization by chunk](PUBLISHING.md#realization-by-chunk)): an edit makes the items, mappings
  and edit targets of the part it stands in and takes over the others. An Enter there, or a join, is
  stated as where the two begin and what differs of what they hold, so it does so too.
- Done. A search measures the runs of its paragraph, and asks for their glyph scaling, where it
  reads them: each row of the shaping says what its runs are wide together.
- Done. The key that names a paragraph's plan is made of its rows'
  ([Owned selected-plan reuse](PARAGRAPH_OPTIMIZATION.md#owned-selected-plan-reuse)): an edit writes
  the few rows it changes and compares no other.
- Done. A paragraph with forced breaks is searched part by part, from one break to the next, and an
  edit searches the parts it changed alone: the others have the lines of the plan they were in
  ([Parts](PARAGRAPH_OPTIMIZATION.md#resumed-search)).
- Done. A justified line with text of both directions and a `letter-spacing` range is worked out from
  its two ends, as one without the range is: the range joins letters of one level
  ([Embedded levels](PARAGRAPH_OPTIMIZATION.md#embedded-levels)).
- Open. The walk of row summaries within the paragraph: about 3 million instructions at 4,000
  sentences, of a letter's 128 and of 205 for twenty characters at once.
- Open. An edit at two places of a paragraph makes the rows between them again. Step 8 matches rows
  by range.
- Open. [What stands round a long paragraph](EDITOR_PERFORMANCE.md#typing-latency): a heading, and
  text handed on by a call, are realized whole, and so is a paragraph whose spaces all stand in its
  marks. The editing index reads all words of a table's cell again for a letter in it. A literal in
  a paragraph's words (`\verb`, `[[…]]`) is lowered whole.
- Open. A Backspace at the start of a list's item sets its words to another measure: all of them are
  shaped again, though the glyphs are those of before.
- Keep. Cutting a shaped run requires `CONCAT_SAFETY_VALID` at both joins with the new
  context checked. Providers without that evidence reshape the affected run. A legal
  line break alone gives no such guarantee.

**4. Composition and pagination**

- Done. A plan says how its paragraph is set and nothing about where it stands, so a moved
  paragraph keeps the plan it had. The driver retains plans past an equal region, extent and
  note cursor at a keep boundary. Failure restores the plan generation with its story.
- Done. A run of paragraphs that moves inside its region keeps its plans unread. A generation
  stores one start a run and derives the rest. Placing is left at a region's end and top.
- Done. A line's place is the one the composer gave it. The frame flow finds the lines of the columns
  an edit's lines end in and makes a line where it is read; no stage places a line a second time. An
  object at a column's top or foot moves only its column's lines, there, as alignment does.
- Done. Drop caps, first-line styles, split paragraphs, tables, balanced columns and paragraphs
  across columns are walked as plain text is, with footnotes too
  ([Tables](PARAGRAPH_OPTIMIZATION.md#tables)). A flow's pages, breaks and written pages are counted
  from its placed lines.
- Done. The search checks spaces and physical edge eligibility in one walk.
  Fitting, tracking and prepared spaces share each original cluster record on
  first use. Successive passes keep the paragraph's text and plan inputs.
- Done. What a changed paragraph's search checks and signs is bounded by its shaping's rows (step
  3), and the counted work counts every stage of the whole edit.
- Open. The plan's lines of a changed paragraph are copied.
- Open. A footnote added or deleted moves every later mark's number. A paragraph whose text holds [a
  changed digit itself](TEXT_COMPOSITION.md#generated-numbers) composes again: three in a hundred in
  Tinos, nearly half with EB Garamond's raised digits, whose 1 and 3 are of other widths. An edit
  that changes the number of a flow's columns takes every note's body anew, by its plan.
- Done. A flow with a path frame or a turned cell finds a run's lines as any other flow does, and
  places those of the pages in view alone.
- Done. Placement takes the ranges of every place an edit changed. A sizing pass has a plan store of
  its own, and a note's measurement stands while its width does, wherever its area goes.
- Open. Where every page is placed, glyph geometry and the display make every line of a page whose
  lines moved (step 5): 12,559 lines for an Enter at the start of the longest text with footnotes,
  where two pages in view take 101.
- Done. Sizing and the estimated retry use body progress while notes are deferred.
  A split carrying the body to another page checks the estimate against cold composition.
- Done. An Enter, a join and an added footnote are counted at all three sizes up to the first equal
  cursor. What grows of an Enter's composition is what it takes by its plan, a record each: note
  bodies, and the lines of a paragraph that is long itself.
- Open. Every layout makes a record of each column and each note area again and compares them with
  the last ones.
- Open. Bound the first attempt of a sizing whose last page count proves too small.

**5. Geometry and display**

- Done. [Line origins](PUBLISHING.md#line-origins) identify retained lines.
  [Display runs](PUBLISHING.md#display-runs) and pending pages share held records.
  Display, inspection and the editing index share page blocks of line boxes.
- Done. A text holds [its own pages](PUBLISHING.md#a-texts-own-pages) alone, and its result
  stands whatever pages come or go beside them.
- Done. A publication's scene and indexes are its texts'
  [runs of lines](PUBLISHING.md#scoped-publication-snapshot), page by page, read by none of their
  lines.
- Done. Which result each page shows of its [repeated
  texts](PUBLISHING.md#copies-of-repeated-texts) is one sequence of pages.
- Done. What a page paints and what the packet holds of it are
  [records](PUBLISHING.md#proportionate-updates), taken by reference while the page's name stands.
- Done. Which pages and lines of the last capture an edit moved, and by how much, is [proved
  once](PUBLISHING.md#moved-pages-and-lines) for its inspection, its editing index and their outlines,
  from the evaluated ranges and none of the records.
- Done. The painter reads colours, strokes and lines [a paragraph at a
  time](OUTPUT.md#strike-rules) for the lines it paints. Where every paragraph holds such a
  word, a letter costs with two pages in view, at 17 and
  at 264 pages, 14 and 25 million instructions for a colour (21 and 147 before), 14 and 24 for a
  strike (22 and 167) and 27 and 37 for an underline (60 and 204). Plain prose costs 12 and 22.
- Done. Paint and packet assembly reserve temporary parts for the changed ranges alone.
- Open. Matching still reads each page of the proof and names every page for paint and
  the packet. Pass a stretch of pages in which nothing changed at once.
- Open. Make [page views](PUBLISHING.md#run-records-and-page-views) over paragraph
  records survive shifted breaks. Preserve origins, notes, spacing, struts and alignment.
- Done. Tables, boxes and the inspection's bands stand with the column whose lines they were read
  from ([what stands behind a column's lines](PUBLISHING.md#proportionate-updates)).
- Done. A page the last display supplies whole keeps that display's lines: they are not placed
  again, and their records are proved by the ranges of lines they stand in.
- Open. Glyph geometry sets aside a record and a run's name for every placed line of a text at each
  edit, those of pages out of view too, and the counted work does not count them.

**6. Semantics, editing and inspection**

- Done in the first release of this step. Each written text has
  [one story](PUBLISHING.md#copies-of-repeated-texts), including a header, footer or artwork
  frame. Placement records hold the frame, pages and copies. All content readers use stories.
  Exclusion from reading order and repetition are independent. Unplaced text can be outside
  reading order without repeating. A repeated story starts its own counters and shares them
  across every copy. The counted tests check that body typing renumbers none of them.
  All bundled examples were compared with the preceding version, including refusals.
  The only change in output is that every story inherits the document’s leading.
- Done. [Semantic records](PUBLISHING.md#semantic-lists-and-editing-targets-by-chunk) follow
  evaluated ranges. The editing targets are a sequence of rows, one a chunk, those of empty
  paragraphs among them. Inspection can share regions.
- Open. Retain label and entry lists and update page references only for moved labels.
  Propagate open links, languages, notes and spans through their actual readers.
- Done. The word and sentence edges of an edit's cells are read near the lines it makes, not over
  its paragraph's whole text ([Selection units](OUTPUT.md#selection-units)).
- Done. The targets of a changed paragraph seek its Texts in their order, each beside the last one
  (`litryn_authored_owner_near`), not from the paragraph's start.
- Done. An Enter and a Backspace are planned from the text beside the place
  ([Displayed seams](EDITING.md#displayed-seams)), however long its paragraph and its line are.
- Open. Bound multiple-flow extent checks and inspection within a long paragraph. Check exact
  authority after every move. Inspect a text holding forwarded inputs chunk by chunk, as one
  without.

**7. Snapshot, packet and transport**

- Done. [Section segments](PUBLISHING.md#update-transport) retain paint, packet and snapshot units.
  [Pending pages](PUBLISHING.md#pending-pages) complete near the view, and those far from it let their
  records go.
- Done. An update carries what showing and editing its pages read. The text, calls, contexts,
  mappings and source that only a person's look into the publication reads are [asked
  for](PUBLISHING.md#update-transport) then. Edit targets, the calls shown, each with its place in
  the tree, and where one stands in for a problem are in the capture's rows, which take their units
  and directory segments from its rows and blocks and say nothing of where they stand.
- Open. Reuse whole stretches through producer, verification and installation. Avoid
  outlining every story, holding each unit individually and rebuilding every page frame.
- Open. Own dispatch through scheduling, handoff, transfer, staging, installation
  and caret adoption in both browsers on both routes. Track the
  [phase goals](EDITOR_PERFORMANCE.md#typing-latency) alongside end-to-end latency.
- Done. Consecutive [pastes](EDITOR_APP.md#typing-and-undo) with separate history steps
  share one publication where the planner proves their spelling and caret positions.
  The counted work compares one insertion and four. The browser checks the order of
  330 different copies, the final caret and a click on an earlier pending page.
- Open. Measure [held Ctrl+V](EDITOR_PERFORMANCE.md#held-paste) through the first usable
  frame on both routes. Include the whole backlog, differing and repeated blocks,
  and growth within one paragraph. Bound the work of a single input as well as a burst.
  No sharing may depend on comparing clipboard contents.
- Open. Bound background batch work and typing cost after completion. Preserve the
  full directory digest, exact bytes and independent reconstruction.

**8. One change stream**

- Done. `litryn_document_change` supplies ordered body splices, node changes and byte
  edits. The driver tracks declared reads, moved identities and prefix convergence.
  Placement reports are diagnostic.
- Done. An edit of a book, a document that includes others, is the splice of its own file: every
  other file's part keeps its nodes and all that follows from them ([FRONTEND](FRONTEND.md)). A
  letter in the main file of eight files costs 8.6, 9.0 and 9.9 million instructions at 17, 103 and
  264 pages and Enter 6.2, 6.8 and 7.7, no more than the same text in one file.
- One sequence of paragraphs. The stages after shaping each kept a sequence with one entry a
  paragraph or a line. One sequence is to hold them, each entry with the results of the stages that
  depend only on it and on its declared inputs; numbering, notes and pages stay on the driver. A
  stage moves only if the code gets clearly smaller and nothing gets slower.
  - Done. Line breaks, hyphenation, a paragraph's setup and its key stand in the rows that hold its
    shaping.
  - Done. A paragraph's space, its struts and its place in a list or block are worked out with its
    lines, in line geometry: the stage between composition and geometry is gone, with 820 lines of the
    engine. A letter costs what it did in every text of the table below, to 1 % at 17 pages, and
    memory is the same.
  - Done. What justification, font expansion, tracking and margin protrusion make of a line stands
    with the composition's lines ([PUBLISHING](PUBLISHING.md#proportionate-updates)): their four
    directories of lines are gone, with 420 lines of the engine. A letter costs what it did.
  - Done. A line's height is measured where it is read and is not kept: line geometry's sequence is
    gone, with 1,100 lines of the engine.
  - Done. A glyph run's record stands with the composition's lines
    ([PUBLISHING](PUBLISHING.md#line-origins)): the runs' own sequence and the search for what changed
    in it are gone, with 1,000 lines of the engine.
  - Open. Line composition keeps a list of its pieces beside the paragraphs' plans.
  - The rest stay on the driver, for their entries are not a paragraph's own: the display's are pages
    and the paragraphs' starts regions; the graph's are items of the authored text, each with what it
    read; and a paragraph's inputs take breaks, keeps and the space above from its neighbours. The
    view holds the realization's sequence and none of its own.
- Open, after the one sequence of paragraphs. Measure a letter, an Enter, a changed style and an
  added footnote at 17, 103 and 264 pages, and finish what still grows with length. The open
  points of steps 2 and 4–7 name the causes known now. `litryn.publication_counted_work` counts
  all four, the style as one that a single paragraph wears.
- Done. A body with many children is read by them in the graph too, at any depth and whatever it is
  the body of ([the graph's text chunks](PUBLISHING.md#the-graphs-text-chunks)).
- Done. Whatever runs over several pages is measured and painted a column at a time, by one function
  for tables, paragraph boxes and rows shown again ([what stands behind a column's
  lines](PUBLISHING.md#proportionate-updates)). No page out of view is placed for a page in view: a
  quarter-turned cell turns with its page, a box as wide as its text reads how far its lines reach,
  and where the footnotes stand follows from the paragraphs' plans.
- What a letter costs, in million instructions, in texts of 247, 1,545 and 3,955 paragraphs (17, 103
  and 264 pages of prose). All are of one Release build (GCC, `-O3`, the editor profile,
  `litryn_publication_locality_tests`): the mean of 40 letters in the second paragraph with two pages
  in view, ten in the `\verbatim`, counted with `perf stat`.

  | Text | 17 pages | 103 pages | 264 pages |
  | --- | ---: | ---: | ---: |
  | Prose | 6.9 | 8.2 | 9.1 |
  | A list | 8.8 | 9.7 | 12.4 |
  | A list in a `\block` | 8.9 | 10.4 | 12.7 |
  | Lists inside items | 9.0 | 10.4 | 11.2 |
  | A quote | 7.3 | 7.6 | 9.3 |
  | A table | 11.0 | 11.3 | 13.1 |
  | A table with footer rows | 13.0 | 14.5 | 14.6 |
  | A filled `\block` | 7.5 | 8.8 | 9.7 |
  | Prose with one quarter-turned cell | 7.6 | 8.7 | 12.2 |
  | A `\block` with `box-width: text` | 8.3 | 13.2 | 21.9 |
  | One `\verbatim` | 81.4 | 384.6 | 953.2 |

- What an Enter and an added footnote cost, by the same build: the mean of ten, each in a paragraph
  of its own on the two pages in view.

  | Text | Enter, 17 pages | 103 | 264 | Footnote, 17 pages | 103 | 264 |
  | --- | ---: | ---: | ---: | ---: | ---: | ---: |
  | Prose | 9.3 | 15.7 | 29.2 | 12.0 | 15.6 | 23.4 |
  | A list | 22.4 | 71.8 | 159.5 | 15.7 | 31.2 | 61.5 |
  | A list in a `\block` | 12.7 | 23.0 | 41.9 | 16.0 | 32.0 | 60.6 |
  | Lists inside items | 18.8 | 32.0 | 55.3 | 15.1 | 25.5 | 44.4 |
  | A quote | 9.9 | 17.1 | 27.8 | 11.6 | 15.7 | 21.6 |
  | A table | 14.7 | 20.0 | 29.8 | 17.8 | 23.4 | 35.2 |
  | A table with footer rows | 17.7 | 21.2 | 28.3 | 21.0 | 25.1 | 30.9 |
  | Prose where every tenth paragraph has a note | 11.0 | 19.1 | 34.5 | 20.5 | 46.5 | 76.7 |
  | A `\block` with `box-width: text` | 10.8 | 20.1 | 37.7 | 12.7 | 21.1 | 34.9 |

- Open. A long `\verbatim` is one paragraph and one literal body, and a letter in it does all of it
  again: the parser reads the body from its start, its text is realized whole, and its lines are laid
  out and captured again. Its body is to be read, realized and laid out by its lines.
- Open. A box with `box-width: text` round a whole text still sums how far its paragraphs reach at
  every letter.
- Open, after the memory of step 9. A new item in a numbered list makes the number of every later
  item again. Of what it costs more at 264 pages than at 17, 137 million instructions, the layout of
  the numbers takes 61, the semantic index 29, the realization 22, the editing targets 7, the
  semantic records 6 and the inputs of layout 5.
- The previous display supplies the lines and their names. On pages built again, the display pairs
  its lines with that display's by the composition's patch, even when another layout supplied the
  plans, and hands the ranges to the inspection and editing proofs after checking their records.
- The row driver decides which ordered rows stand, including displaced pages and
  the columns of a page. A reader can supply a candidate in the remaining range. Every
  candidate has to pass the same check as the row at that position.

An authored splice can identify changed source. It cannot certify a shaping join,
a generated number, a placement after a changed keep or note, or the authority of a
relocated caret. Those need declared reads and result checks. A retained publication
can predate several edits. Without a trusted relation to it, rebuild or check in full.
Checks of cold output, exact byte equality, dependencies and ownership stay outside
the removal count. A count of identifiers would mix all these responsibilities.

**9. Memory**

- Done. An idle session holds 473 KB a page at 264 pages, within the
  [500 KB](EDITOR_PERFORMANCE.md#capacity) it may. Display, inspection, editing and section records
  stand only for [the pages kept](PUBLISHING.md#the-pages-kept), and are made again when they are
  needed. The shaping of every paragraph stays, [by field](PUBLISHING.md#proportionate-updates).
- Open. Keep the stages' records of each line and the composition's lists by field too. They are 133
  of the 473 KB.
- Open. Open, and complete every page, a window at a time, so that neither peaks with the document's
  length. An Output of a long document reads its pages a window at a time likewise.

**After step 8**

- State in each stage's private header what it reads, what it borrows and for how long, what it owns
  on success and who frees it after a failure, tested with two older publications held.
- Divide `src/publishing.h`: the value types every stage reads apart from the graph and its builder.
- Divide `src/paragraph_optimizer_fast.c` into measuring, searching and restarting, so that neither
  search calls the other.
- Run clang-tidy over every production unit, not the changed ones alone, with one scope stated in
  [STYLE](STYLE.md) and [VALIDATION](VALIDATION.md).

**10. Source widget**

- Done. [Projection](EDITOR_APP.md#source-projection) resynchronizes around an edit.
  Simple text shares the session snapshot after any BOM.
- Open. Avoid moving every later run or atom and copying the complete session or
  normalized text per edit. Keep the whole projection and patch as oracles.

The [capacity requirement](EDITOR_PERFORMANCE.md#capacity) applies to each edit.
Measure retained and peak memory together, including the last whole publication held
beside a stopped one.

### A PDF of 264 pages in under 3 seconds

`litryn compile` takes 4 to 5 seconds for 264 pages of prose on the reference laptop.

**Design:** make only what the output reads. The editing capture and the inspection serve a click
and an edit; no output asks for them. Left-aligned text costs half as much again as the same text
justified: refuse a line as too short from its prefix widths, before composing it, and shape a
hyphen only where a line can reach it. This runs beside steps 1 to 9 and never delays them.

**Acceptance:** the same breaks and the same bytes in every output of every example, the time on
the reference laptop, and instructions at 103 and 264 pages, justified and left-aligned.

### Drawings

After the performance steps and the [decided changes](#decided-changes-not-made-yet). Flow charts,
diagrams of formulas, curves with axes, trees and charts, as TikZ and CeTZ draw them, are the
document's own objects and commands, with no separate drawing language.

1. **Lines between named objects:** `\line(from: read, to: check.left)`.
   - `\rectangle`, `\ellipse`, `\path` and `\group` take a name first, as a frame does; `\image`,
     whose file comes first, and an artwork's use take `id:`, which no artwork's input may be called.
     From Lua the same; the names in a drawing made by Lua are that drawing's own.
   - `read` alone aims at the object's middle and stops at its edge; `read.right` and the other
     words of `content-align` are points of it. `from:` stands in place of `x` and `y`.
   - The arrow's tip ends at the outside of the object's line. A style can set arrowheads
     (`\style(for: \line, stroke: (end: arrow))`).
   - The line and what it names stand on one page, in one artwork or in one `\group` set in text. In
     an arranged group the line takes no cell.
   - To the driver it is an ordinary dependency, with no rule of its own. In the editor it follows
     the object; deleting the object leaves the line where it stood.
2. **A `\group` set in text takes what one on a page does:** any number of objects, where today the
   second is refused, and frames, with `inset`, which an artwork's frame takes too. An empty
   `\group` in a grid keeps its cell empty. **A frame without `width`** is as wide as its longest
   line, and breaks its lines at the edge of its page or group, in text at the column's width.
   Columns and shares of the width need a written one.
3. **`\path`** gets curves with two control points, `\to(x:, y:, controls: [(x:, y:), (x:, y:)])`, and
   arcs, `\to(x:, y:, radius:)` with `direction:` and `long:`.
4. **Lines with right angles,** `route: elbow`, straight after these.
   - They follow the nearest arranged group that holds both objects, not the distance between them:
     right and left in a row, bottom and top in a column where no side is written, a turn in the
     middle of the first gap on the way, and a line that goes round 5mm outside the group's cells.
   - In a grid and outside an arranged group they are right and left where the two overlap in
     height, otherwise bottom and top.
   - Where one side is written, the other is the one with the fewest turns. An end that is a point,
     a corner or the centre has no side: the way there is the one with the fewest turns.
   - `turn-at: 8mm` says how far from its start the line first turns, `corner:` rounds its turns. It
     does not look for other objects in its way.
5. **Labels on lines,** `\line(…){Yes}`: level text, which `\newline` breaks.
   - It stands beside the middle of the line's longest piece, of equally long ones the last: above a
     level piece, to the right of an upright one. `label-at:` takes a share of the line or a length
     from its start, `label-side:` `top`, `bottom`, `left`, `right` or `center`, which is on the line
     and interrupts it, `label-style:` a text style.
   - These options, `route`, `corner` and `turn-at` can stand in a style, so that one serves a chart.
   - A line or a label takes no cell and counts for the drawing's size on every side: what stands
     above or left of the boxes moves the drawing down or right. The same for what an artwork set in
     text draws above its origin, which runs into the text before it today.
6. **Drawings made by Lua:** labels also in running text; lists, colours and text as inputs; `sin`,
   `cos`, `exp` and `log` with the same result in both Lua engines; a failing script says why and on
   which line. Plots, trees and graphs are then Lua libraries, not commands.

The manual's first flow chart is an arranged group, whose lines are level whatever its boxes hold.

### Lua in documents

After the [drawings](#drawings), in this order, Lua in a document comes close to Typst's scripting.

1. **`string`, `table` and the rest of `math`,** with the same result in both Lua engines. No text
   function ever cuts a letter such as æ in half.
2. **A sign and a Stop button for a long script,** in place of a fixed number of steps in the editor:
   - Lua runs in pieces: the count hook pauses the script (`lua_yield`), the engine takes typing and
     Stop, and the script goes on. Tried in LuaJIT and Lua 5.1: a piece of 100,000 steps took under
     1 ms, and an endless loop could be stopped.
   - Layout never waits for a long script. It takes the last result, or what stands there before
     trust, and the finished result arrives as an ordinary change. A short script ends within the
     same update, so nothing flickers.
   - After half a second the status bar names the command, shows how long it has run and offers
     Stop. Pressing the name goes to the call.
   - A stopped call is a problem at the call, as a failed one is. It runs again only when its Lua or
     its inputs change, or when the person asks. Nothing is exported while a call runs or is stopped.
   - Each result is kept by its Lua, its inputs and what else it reads, through the driver, with no
     rule of its own. Today typing in a paragraph runs its calls again, `litryn compile` ran one call
     in text three times (120,033 steps for a loop of about 40,000), and 2,000 small calls add about
     0.3 s, against about 0.02 s in Typst.
   - The counter is read every 1,000 steps, not after every step.
   - Where nobody watches, `litryn compile` takes a limit that its owner sets, in steps and not in
     seconds, so that every computer gives the same result. A memory limit stays, far above 4 MiB.
3. **Inputs:** records, lists and formatted text, in commands, artworks and values.
   - An input with a type in it must be given: `rows: [(month: string, value: number)]`,
     `note: inline`. One made of values is its own default: `ticks: []`, `marks: [1pt, 3pt]`,
     `note: {Own figures}`, in braces inline text. A colour written as a record stays a colour.
   - In an artwork, `\note` in a frame's text shows formatted text given as an input, as a string's
     name does today.
   - A mistake is told at the value in the call, before any Lua runs. Lua gets `error("…")`, whose
     sentence is shown at the call.
   - Values that count or add up a list are left out: a total needs Lua.
4. **A command's Lua calls other declared commands,** those of libraries too.
5. **CSV and JSON files,** as [planned](#extension-utilities-data-driven-publishing-and-caching).
6. **Reading without pages:** how many headings and figures there are, their numbers, and the width
   of a text in a style.

### Further compositing

**Design:** `mask-mode: luminance` beside `mask:`, luminance defined over sRGB-encoded values as PDF
`/S /Luminosity` and SVG masks define it. Photo adjustments are not language
([LANGUAGE §10](LANGUAGE.md#10-language-versus-gui)): the editor captures an adjusted photo as a new
image. No effect is approximated or omitted at export; a filter with no exact PDF form needs a stated
rasterization profile first. **Initial use:** a photograph masked by its own luminance. **Owner:**
`src/text_svg.c`, `src/text_svg_pdf.c`, `app/native_scene_effects.c`, `src/publishing.c`.
**Acceptance:** PDF and SVG render the
same exact formula against an independent pixel oracle; neutral documents keep their bytes.

### Editor workspace: the two workflows it is accepted by

The workspace is done when two whole pieces of work go through it in both browsers on both routes,
from an empty document to the finished file, without a line of markup. A writer writes, revises and
exports an illustrated report: headings, contents, footnotes, a table, pictures with captions, a
header with the page number, a PDF. A designer sets the magazine example Field Notes, packages it
with its fonts and pictures, and opens the package elsewhere, where nothing in it runs before it is
trusted. Each is a browser journey that presses what a person would press.

### Editor workspace: snapping and a starting view

**Design:** dragging or resizing an object or frame snaps, exactly, to page edges, margins, column
edges and gutters and to other objects' edges and centres, with a visible guide and a toggle; the
snapped position is written as the same exact source lengths a typed value gives, never a rounded
screen coordinate. The editor opens on a view listing recent documents and the example gallery, and
returns to it from any document. **Owner:** `apps/editor`. **Acceptance:** a browser journey that
drags to each target and reads the written source; the starting view by the walkthrough's first
step.

Pages' thumbnails show each page's shapes and pictures and greek its text, from the paint the
preview holds. The text's own pixels at that size are a possible later choice, not a commitment:
they would cost a page's glyphs per row drawn.


### PSD and AI placement

**Design:** PSD and AI are proprietary; an AI file saved PDF-compatible is placed as a PDF under its
`.pdf` name. TIFF is read and is not this item ([LANGUAGE](LANGUAGE.md#image-files)). **Until then:**
each is the image path problem, naming the formats admitted.

### The AMS symbols in maths

On hold. **Design:** the symbols and commands of LaTeX's amssymb beyond the closed subset
([LANGUAGE](LANGUAGE.md#maths)). **Owner:** `src/math_parse.c`, `src/math_layout.c`. **Until then:**
a name outside the subset is refused at the maths, located (3150).

### Caret places of a ligature

**Design:** `litryn_cluster_cut` takes the borders between a ligature's letters from the face's own
caret places (GDEF's ligature caret list, a variable face's at its instance), read with the glyph,
in place of even shares. **Owner:** `src/cluster_parts.c` and the shaping adapter. **Until then:**
the letters share the glyph's box evenly ([OUTPUT](OUTPUT.md#clusters-and-graphemes)).
**Acceptance:** nothing painted changes, and a face without the list keeps even shares.

### Line breaks at rare signs

**Design:** every line can end where UAX #14 lets it. Of 100,000 random texts of a few signs, drawn
from every class, 162 still differ from its rules: a line ends after a virama between two letters of
Balinese, Javanese and like scripts (63 of them), a quotation mark or a joiner with a combining mark
after it counts otherwise than without, U+2768 counts as an East Asian bracket, and a number that
begins with a point can be parted from the bracket before it (`$(.5`). **Owner:**
`dependencies/libunibreak`. **Until then:** a line with such signs can end at another place.
**Acceptance:** no text of that kind differs.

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

### Figures drawn in a document, in reflowable output

**Design:** reflowable HTML and EPUB ([OUTPUT](OUTPUT.md) "HTML and EPUB") write a figure whose
picture is a drawing, a placed SVG or PDF page, or several paint records as SVG cropped to the
figure's box, its alternative text as the SVG's title, from the SVG writer's own painting of the
figure's subtree. **Owner:** the SVG writer (a region entry) and the HTML builder. **Until then:**
such a figure is written as its alternative text, counted, with a CLI warning and a note in the
Export dialog.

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
filesystem `require`, macro frameworks, code that changes every element, and Lua that reads final
positions on the page. Reconsidering any needs a separate design that preserves
Litryn's stated ownership and composition guarantees.
