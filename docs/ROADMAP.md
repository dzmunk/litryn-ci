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
  proof, display and geometry, page semantics and the sections take it up to the last exact page,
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
[PUBLISHING](PUBLISHING.md#realization-by-chunk)). The table below tracks which later stages
still match records, walk unchanged ranges or rely on `litryn_native_edit_records` and
`litryn_native_edit_lines`. Finish through step 8 before resuming the workspace rebuild.

**Remaining work and order**

1. Carry the authored update's splices, moved identities and changed named reads through
   realization and the evaluated view to shaping. Consume their driver ranges directly. Today
   `pair_window` rediscovers matches inside each changed range and, without a compatible
   predecessor, over the whole story. Retire both uses and the signature edit graph together.
   A moved node nominates the previous chunk. Its inputs still have to match, including
   its new prefix and typography. Without a trusted predecessor, build fresh. Keep an
   independent full computation for verification. A fresh build must not become the usual
   route for notes, split, join or a second layout pass.
2. Within a changed paragraph, reuse complete runs with equal shaping inputs and proven
   equal surrounding context. This includes changed numbers without classifying the edit
   by its characters. For a cut within a run require certified concatenation safety at
   the boundaries on both sides, with the new context shaped far enough to verify the
   join. Breaking a line and concatenating glyph sequences have different requirements.
   HarfBuzz supplies the capability. A provider without `CONCAT_SAFETY_VALID` can still
   share whole runs with matching context but must reshape a run whose join it cannot
   certify. Keep exact cluster, feature, direction, level, script, font, mapping and
   positioning checks against a cold shape.
3. Use the same change stream and prefix convergence for composition, geometry, display,
   semantics, targets and encoding. Replace the remaining local proofs as their readers
   switch over. Track shifted records and residual whole walks even where the changed
   records are already shared. Rank independent walks by their growth in instructions
   and records at the largest size, with prerequisite changes first.

**How to choose and accept a change**

For each performance change record before and after instruction counts for the affected
functions in the commit, with the build, fixtures, positions and scope. Use steady Callgrind
counts (three edits less one, divided by two) for a letter at each size, split and join near
the start, and `tests/counted_work.txt` for every stage. Report prose and notes separately.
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
  and no record made, and pagination stops as soon as a page starts where it did. Records that
  are a page's alone (its frames, generated content, running heads, page number) are made again
  only when what they read changed.
- *Relative numbers.* No record holds an absolute number. Source positions count from the chunk's
  own authored node, which the authored rope already places by relative widths, so a note's body,
  wherever it is collected, keeps its source when an edit before it moves its mark. Logical
  offsets, items, mappings, occurrences, glyphs, clusters, lines and targets count from the
  chunk's start; page geometry from its page, as it already does. An absolute number is its
  chunk's base plus its own. The story's text is its chunks' bytes, never one copied buffer.
- *Descriptors.* Each stage has one descriptor per chunk: the chunk, its counts, and its bases in
  every space, the absolute numbers of its first records. Bases are derived, never stored in a
  record: logical, item, glyph and line bases are the counts before the chunk, summed again from
  the edit on; a source base is the position of the chunk's own node, which the authored rope
  gives, not a sum in reading order. The descriptors are entries of the persistent `src/blocks.h`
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
  Held twice today: a glyph geometry line repeats its line geometry line's extents, advances and
  hangs and the composition's interval; a display cluster embeds a whole glyph geometry cluster;
  the display, the editing index and the inspection each hold a box per line, which the scene
  and the packet compare line by line; what the sections and the inspection packet both carry is
  not yet listed. Each goes to one record: a line's box its paragraph's, read through the page's
  views by the display, the editing index and the inspection (a page chunk of boxes held by all
  three is the step on the way); the display's clusters and glyph geometry's lines references to
  the records before them; the sections and the packet listed, and merged everywhere but at the
  wire.
- *Bytes for what is shown.* The reply encodes the pages in view, and the pages a reader asks for,
  from their views; the rest are encoded when idle. A page whose views and own records are the
  last ones is sent as unchanged; one whose lines moved sends its views, not its lines again.
- *Counted work.* Each stage counts the records it makes, copies, compares and encodes in a
  publication. A test edits a letter, an Enter and a Backspace near the start of plain prose of
  17, 103 and 264 pages and with notes, and requires every count but pagination's equal at every
  length, and pagination's at most a few words of work per later page. Work that grows with
  the document fails a test, not a profile.

The proof (`litryn_native_edit_records`, `_lines`), the patches and
their flags go: the driver is the one route, the full build its control.

**Steps.** Each lands alone, equal to the full build under verify, and is measured on a letter
mid-text, and an Enter and a Backspace near the start, at 17, 103 and 264 pages of plain prose
and at 19 and 119 pages with notes, in the view and the whole publication; its counts kept equal at
every length by the counted-work test.

| Step | Replaces, or measured | Main risk |
| --- | --- | --- |
| 1. The container: `src/blocks.h` with chosen metrics and fold summaries, its oracle against flat arrays | Landed: six sums, flags folded by OR into every range, and entries holding references (`litryn_blocks_init_held`); opening 103 pages and a letter there within 0.4 % | a fold that is not associative |
| 2. Descriptors for realization, itemization and the evaluated view: the text, suppliers and boundaries in their chunks, source relative to the node; the driver with identity and prefix values | Landed: `src/chunk_driver.h` (chunks known by their nodes' identities, counts in six numberings with derived bases, prefix values, reads by name; the walk, staged commit and sequence equality) with realization and the view on it, replacing `splice_items`, the view's `splice`, `takeable` and `plain`; a letter in a paragraph holding a note's mark, in a note's body, a list item or a heading is taken, each generated number a read of the semantic index, and the edit map moves kept records. The descriptors are entries of the persistent sequence, the unchanged runs taken by reference, and an index from node and read name to chunks finds what a change names, so the walk's work follows the chunks it makes and the numbers its chunks read. A table's cells are chunks of their own, its tables, rows, cells and the gradients in the typography's store that a chunk made again shares; a `\ref` reads what it shows of its target's semantic entry, named by the target's node, so a letter in a cell, beside a table or in a reference's paragraph is taken. The walk makes a run of consecutive chunks whose nodes were replaced as any number of chunks (a split, a join, an item added or removed), the replaced chunks' keys taken out of the last index and the made chunks' put in, each key's work logarithmic (chunks known in the index by order labels, the index a persistent B+ tree shared between sequences). An edit that makes k of the text's items again as m (a split, a join, a paragraph, item or heading added or removed) is stated by the authored update's change (`litryn_document_change`: each splice's first item and how many it had and has, every other node keeping its handle, as no edit gives a live node another: a removed node's handle is left a hole until compaction renumbers the store, PUBLISHING "Node handles"), and realization resumes inside the story: each chunk's prefix value is what the flow hands on between paragraphs, the walk starts at the nearest earlier chunk handed a resumable one on a typography store derived from the last (`litryn_typography_store_derive`, the pooled records shared), the assembly resumes at that chunk's item and pauses before the next chunk a walk may resume at, and where what the walk hands on there is the last one's the rest is taken and renumbered; the edit map has occurrence and context spaces. An inline object's or maths' record is its chunk's: a walk takes each with its chunk, its notation and artwork name copied, and the view holds its own copies, so a letter beside, in or around maths is taken; a picture on lines of its own is its paragraph's chunk's too, so a letter beside one is taken. A `\contents` makes each entry a paragraph and a chunk of its own reading its heading's entry by node, the page the settle pass's table sets for it and, on the first entry's chunk, the listing (which entries of its kind there are), each read naming the contents' node as its reader; an entry whose value changed is made again alone from the entry now (`litryn_text_flow_generated_alone`), and a driven realization records its chunks' page reads for the settle passes from its sequence's index (`litryn_driver_sequence_readers`), so a letter in the text or in a heading's title beside a contents is taken; a story whose driven realization found every value its chunks read unchanged takes the paragraph-local edit though it holds headings, labels and links, so a letter beside a contents lays out, paginates and signs as one in plain prose does. The walk reads again only the names whose values may have changed: the session keeps what readers read of the last publication's semantic index and a driven realization states against it which nodes' entries and which listings changed (`litryn_semantic_changes`), so a letter in the text asks no entry and a letter in a heading its own; each settle pass states against the session's table of the last publication's settled pages which entries' pages changed, and only those pages are read again (an Enter pushing headings onto later pages reads theirs). The view takes such an edit too, the last view's records but for the map's runs of chunks (`litryn_evaluated_taken_from` states each), and the semantic lists, layout inputs and editing targets take each run alone, never the paragraphs between them. The prefix value counts the store's boxes, tables and gradients, which the walk's store holds as many of where it resumes and the rest are taken with their chunks (`litryn_typography_store_take`), so a walk resumes past them too. In a footnoted story a text walk pauses before the bodies collected after the text, and a body made again (its note replaced, or its number moved) is walked from the nearest body boundary, the assembly entering just the bodies asked for (`litryn_assembly_request.footnotes`), the notes the made items hold placed by the order of their marks; the edit map states each run of walks apart (`litryn_edit_map_runs`). The publishing graph reads each text by a driver sequence of its items, each chunk the nodes in it the graph's walks read (names, the semantic index's reading, style uses, inserted pages), and the session derives the next graph's sequence from the last under the authored updates since by the replaced items' chunk identities ([PUBLISHING](PUBLISHING.md#the-graphs-text-chunks)), so a letter makes one item's chunk and plain prose is not read. Open: the graph's expanded pages, each page's record and label made again every build; a graph's reading of many notes or headings reads every item holding one; a paragraph directly after a heading walks from the heading, held for keeping with it; a box, table or gradient added or removed walks on to the text's end, as every later chunk's counts move; a note added past every body made again (the last note, numbering none anew), a generated note, an endnote and a text a `\block` wraps make the story whole; the HTML writer compares a range edit's chunks from both ends, the held ones by their suppliers, and writes again a kept chunk whose records name the story's occurrence beside its own (its numbers past the range moved but not that one); a changed number makes the story whole though the walk would find just its readers, but for a contents' entry; an entry in the text's first chunk (the first of a contents opening its text), one whose level or listing changed, and one a walk reaches (an edit adding or removing chunks) are made by the walk or with the whole story; a story whose every page read settles at the first pass keeps that capture as the assumed one, so the next edit's realization is not driven; a reference showing a title (its text itemized unlogged, as a title may set maths and a tab) is not made again alone; an artwork's block use, a problem's stand-in (a missing file's picture among them), calls' values, page references and running heads hold records beside the chunks or read layout, and are made whole; files changed since the last publication make the next realization whole, as the change states the Source's edits alone (a picture's chunk reading its file's state by name would make that chunk alone); an edit in a story holding inline objects or maths is walked from the nearest chunk handed a resumable value, not remade in place, as a chunk holding one replays no fragment log; the first settle pass, which reads the assumed page, asks every page a contents reads, and with an evaluated index (calls) or no kept reading every name is asked; the edited item's nodes are listed by walking its subtree, which the authored update could state; the authored store is compacted only in the edit whose holes pass half of the handles (PUBLISHING "Node handles"), that keystroke paying a whole publication: compaction at idle needs a same-revision authored generation that every handle-keyed cache checks, and then no keystroke ever pays it; a walk of every node (`litryn_authored_result_next_node`) runs per keystroke only over the edited fragment, twice (its document forms and its eligibility for reuse), in prose, notes and mixed texts up to 264 pages, under 0.01% of a letter's instructions there, with `litryn_document_evaluate`'s standing array, sized by the handles, at 0.2%; the walks of the whole document did not run per keystroke in those texts, and each is a pass over every handle when it does: Lua bodies (`lua_of_file`, `litryn_publish_nested_setup`), problems (`source_problems`, `litryn_editor_session_problems_from`), maths (`document_maths`), missing values (`missing_nodes`), quoted styles (`quoted_styles`), a graph whose nodes are not listed (`graph_nodes_begin`) and fonts with code (`has_code`) | a generated number read but not declared |
| 3. Shaping, line breaks and hyphenation as entries, each paragraph's signature kept with it | `same_identity`, `join`, the analyses' renumbering. In part: line-break opportunities and hyphenation spans and candidates, each paragraph's in a reference-counted chunk relative to its start, both sets of descriptors shared in ranges by the persistent sequence, the index locating unavailable spans by its sums. Placement totals selected automatic breaks with overflow and tolerance as it outputs paragraphs; shaping's records held in chunks as pieces, and a keepable paragraph's signature holding its text chunk in place of its bytes and records; a kept run's key read again only where the new typography store's strings differ from those it names, a store's offsets being determined by its content; each values record signed once a shaping; against the typography store its signatures were made with, which the paragraph-local realization keeps, or a store derived from it sharing its records, which a resumed realization builds (`litryn_typography_identity_shares`), a paragraph whose signature holds the chunk now at its place with contexts pointing at the same records is kept unsigned, so a letter signs one paragraph and a split two (`shapeReuse`), and signature bytes are appended. Kept shaping paragraphs and runs remain in their original chunks. Pairing keeps equal runs at the front and back and searches the middle for separated changes within a linear budget, falling back to one shift for dense changes, with the runs made again stated to line breaks, hyphenation and the plans (`litryn_typesetting_report.changes`), which keep the same paragraphs, so marks renumbered across the story shape only their own paragraphs and bodies. Paragraph inputs and setup are shared driver sequences, including struts, moved breaks, placement facts and the identity words read by composition ([PUBLISHING](PUBLISHING.md#realization-by-chunk)). Setup is retained with the shaping across sizing and publication. Matching outer runs around changed ASCII numbers replay their glyphs when the paragraph context and keys permit ([PUBLISHING](PUBLISHING.md#realization-by-chunk)). Open: changed paragraphs still resolve fonts and build records again. Runs between changed numbers, changed paragraph ranges of unequal count, first-line styles, objects and drop caps can still require full shaping. Kept ranges share pieces by byte and item displacement. Matching stamps and shared stores let shaping take all the evaluated driver's unchanged ranges. Signature slots stay in place, the block index orders them and pieces supply current item, paragraph and run positions. A realization building its store afresh signs every paragraph again | a font question asked of the story |
| 4. The plan store and composer: an entry's plan with its cursor in and out, convergence by the prefix cursor | `splice_range`, `splice_refusal`. A splice replacing k paragraphs with m places the paragraphs after them from their held plans until the cursor carried into a keep group's first paragraph is the one the last placement carried into the paragraph it was, then takes unchanged ranges from the prior sequence, held once for staging. Only the lines it composed are checked against their composition, and the frame flow and the display take the paragraphs and pages past the placed ones, moved, and compare a placed paragraph's lines with the lines they were. Where no later region absorbs a changed line count (full regions, widows and orphans keeping paragraphs whole), every paragraph to the text's end is placed so, while the pages past the view are left undecided and unsigned until shown, and a paragraph moved inside a region makes a placement record alone, sharing its plan's lines; one moved across a region's end replays its breaks through the exact placement and makes its lines again. The splice takes one range of paragraphs, stated by the paragraph-local proof, which marks renumbered across the story are not: their paragraphs are composed and every other paragraph's plan taken by place, the paragraphs placed from the start. In part: the store's generation the driver's sequence of reference-counted per-paragraph plans and a paragraph-local edit the driver's walk over it (the edited chunks named, each later paragraph placed from its plan until the cursor handed into a keep group's first is the last one's, the rest taken by reference, keys looked up only in the plan of the paragraph each stood for, no key index made), each a placement (cursors in and out) holding a shared body of the key and lines relative to the paragraph and its start, a paragraph-local edit holding every other paragraph's plan and making only the edited ones', its refusal asking the store once whether every plan is ready; only the edited paragraphs' lines checked against their plans outside verify, and a composition taking an earlier paragraph by its plan's identity checking that paragraph's lines against the plan only under verify, and after a walk taking runs of the store's composition (the paragraphs the walk took, and each placed paragraph that kept its plan) and reading the placed paragraphs' plan lines alone (the justification and expansion still read a map over every paragraph, filled from those runs); the spaces justification moved and the fragments expansion scaled counted with each paragraph's records; a composition's lines, bidi runs and paragraph records pieces as its other records are, a taken paragraph's read by reference through accessors and a sequential reader, not copied, and a composition holding the bases of only the paragraphs it composed. A plan's key holds a number in a run of its own by its glyphs and edge hangs, not its digits, so a paragraph whose renumbered mark keeps its glyphs and hangs takes its plan, with a new identity where its digits differ. Each composed line names its origin, the composition that made it: a restored, moved or replayed plan keeps its lines' origins, and a paragraph composed again keeps those of the lines its resumed search takes from the last selection, in whole runs of at most 64 lines, so a letter makes at most the lines it changed and one run on either side; a plan holds its origins as run segments by reference, its own even where its key is a twin's, so no two lines share an origin ([PUBLISHING](PUBLISHING.md#line-origins)). A command of several changes in a story's text (Replace All, several carets, a style set over paragraphs) states one splice per run of paragraphs holding them, as several commands before a publication do, and holds the first pass's pages where each run's lines stand. Open: a first composition that runs (an edit moving lines beside a contents) is proved against the settled capture, whose contents entries read the settled pages, so it lays out whole. The design: every stage's last is per pass, each pass reading what the same pass made last, held through the driver's sequences keyed by pass: the story result (its capture, itemization chunks and evaluated view, which the story store already keeps beside the settled one for every story that read page values: 13.4 MB at 264 pages of contents, the view among it) and the plan store's generation, whose size per pass is to be measured; a pass reading another pass's last for one stage alone is refused, as it made a first composition's view and targets whole; a failed preparation's stores keep work, by design and unseen in any output (a shaping whose line-break analysis failed is kept with the earlier breaks, which no patch accepts), so the next preparation's work and allocations differ from one after no failure; the plan identity not kept when an unchanged document is composed twice over the same store (a publication failing after its composition joined the store, then the next composing it again), so a contents entry's paragraph shows a new identity and the next letter beside the contents is not one paragraph's, fixed by the plan store's backdating (its checks, `plans_composed_twice` and the contents case of the splices' allocation sweep, run as pending); the splice taking several ranges, each from its own statement, the proof stating one; the optimizer's result written line by line, numbered across the story, so a letter writes every line's plan, placement and scaling records again from the held plans; a search converging on a kept search takes the tail's selection as one state and finds its lines as one run of the tail's plan, but sets the taken lines into that result and the plan store's new body line by line (counted copied: 0, 322 and 0 lines for the counted letter at 17, 103 and 264 pages), and copies the justification and expansion records of unchanged lines from the last result (1,976 for Backspace at 264 pages), both to go when the composer's result is per-paragraph chunks held by reference; the sealed generation's index, justification and expansion segment maps made again over every paragraph; justification and expansion builds and the layout's tracking walking every line; a letter near the start of a long paragraph that changes the layout to its end (a phase shift) composing every line it changes (3,251 lines, 6,400 edges in 1,300 repeated sentences, 1.3 s a letter over three), and at 3,000 lines the first tolerance pass and its hyphen-free pass fail and keep no search, their parked starts composing only their lines to hyphenation breaks with each letter (321,000 edges, 1.4 s a letter on the laptop), though a letter that leaves the layout past it as it was converges by cost to go ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#cost-to-go)); the kept text compared with the new one record by record up to the edit, and each kept search's list of chunk entries written again with each search; replay reading each break, origin and fitting flag on its selected line, the result reading selected lines, origins, placements and scores from kept plans but still writing each paragraph and its bases, and justification and expansion taking shared ranges under matching settings and visiting individual paragraphs where the records or settings differ, tracking borrowing the expansion lines when no letter spacing can change, line composition taking runs but copying its result's vector of pieces with each build (per-chunk records next, then notes, anchors and spans on the same walk); moved lines use the common fit and footnote placement without composing them again at equal measure, but an Enter in a text with notes moves a note area, so glyph geometry finds its change over every line (counted, never made whole), which page views fix. A local walk finds repeated plans by the same input hash as a whole build, in the driver's record index. Each candidate still needs the full key comparison | a keep, note or span carried past the converged paragraph |
| 5. Line and glyph geometry and display as paragraph records and pages as views over them; a page's views written again when its lines moved, its records made again only when its own inputs changed | `local_page`, `litryn_native_edit_lines`. In part: under the paragraph-local proof a page away from the edited paragraphs takes the plan generation's placed lines and signatures without being placed or signed; the stop is found from those takes before any page is decided, and a page past it that nothing took is left undecided and unsigned until it is built (without the proof every page is still signed in order before the stop); glyph geometry checks only the lines it reads, and only built lines count toward record storage; decorations, colours and strokes no context has are not looked for; line geometry a driver stage of one chunk per paragraph, a paragraph kept before or after the edit taken by reference unmade and its numbers derived from its bases, the sums before it, so an Enter at the start writes nothing for the paragraphs after it ([PUBLISHING](PUBLISHING.md#proportionate-updates)), its struts compared only for the paragraphs the layout's inputs state made again, with their next neighbours; block layout a driver stage too, each paragraph's spacing and positions relative to it, made only where line geometry made a paragraph or the inputs state its spacing changed; the frame flow placing from the edited paragraphs only until its cursor equals the last flow's, then taking the rest of the last placement, moved; the display's lines and line boxes held per page in reference-counted line chunks relative to the page, a page whose lines the signer took or matched sharing the last display's chunk, and each line checked against its composition only where it is built; the display holding its composition by reference, the plan store's generation committed only with the publication that made it; each line chunk holding its paragraph range, by which the render frame checks a page's lines and `litryn_native_edit_lines` finds the edited paragraphs' lines on the pages reaching them (over every line too under verify), the render frame checking only the mappings its composition built; margin labels found by their objects' paragraphs on the pages reaching them, and outline bounds passing a skipped page's lines whole; layout's inputs per paragraph taken from the last capture's but for the paragraphs the view made again, those whose reads reach them and those handed another table space, while the paragraphs' placements are not kept at all: an explanation makes them when asked, from the layout's own records and the view's mappings; glyph geometry checking the boxes and lines only of the thread's columns holding lines the flow placed, and a page it takes and leaves pending asking its lines' reuse only when it is built; glyph geometry's clusters, glyphs and turns held only in glyph runs of at most `LITRYN_GLYPH_RUN_LINES` lines of one paragraph, their records relative to their lines and packed losslessly, each run with a record id from the session's counter ([PUBLISHING](PUBLISHING.md#run-records-and-page-views)); glyph geometry's runs chunks of the chunk driver named by their lines' origins, a walk making again only the runs from the composition's patch until one the last sequence holds and taking the rest unmade, the change found over every line only where the walk does not stand (overset, a table moved to another frame), counted ([PUBLISHING](PUBLISHING.md#line-origins)); the display's records held in one chunk per glyph run, a run taken whole taking its chunk by reference and a page reading its runs' chunks through pieces placed where they stand ([PUBLISHING](PUBLISHING.md#display-runs)). A display holds its itemization's source index (its chunk places, suppliers and the chunks' source spans in order, nested as a footnote's body in its paragraph, made with the chunk allocator) by one reference, from which a reveal reads a source position's place in the text by halving over the spans and at most the spans holding the one found. Open: the realization appends every chunk place and orders the spans each edit, O(document) per letter (a known growing row); the end state is page views holding their paragraphs' chunk references and the least source byte each page's text starts at, the source index then held per page rather than per display; a long paragraph's shaping and inspection are made per paragraph, so a letter in one costs time linear in its length; a page's chunk of pieces made again whenever its lines move, where pages should be views of runs; the display holds page and line signatures together by reference, with a copy across allocators. Native edit capture accepts its line-move candidates by line signatures and the paragraph proof (`app/native_line_edit.c`) compares them outside shared pages, where both should read line identity (origins and run ids); the packet's moved line units standing by the capture's proof, since a unit holds its line's regions and cells, which the display's match does not prove: once display runs carry their lines' regions and cells, the packet takes its units per run by the same identity; those inputs copied whole every letter, as layout reads them as story-wide arrays; glyph geometry's lines, the display's page directory and line blocks written for every page, its readers (native edit capture, semantics, scene assembly, inspection bands and packet, inserted-page anchors, marks for flows with page breaks, signature generation on pages without a take, line comparison on pages without a match or a shared pending block in place, figure collection for stories with objects) walking every line through accessors, the flow's checks of its input, note checks and frame alignment. Patched frame inputs limit strut and spacing comparisons to the affected ranges. Without that proof each retained paragraph is checked. Tracking can still visit every line with adjustable letter spacing. Margin protrusion takes line ranges at once where the composition patch and the retained plans agree, checking advances and alignment elsewhere | a page reading a value it did not declare |
| 6. Semantic lists, editing targets, page semantics and inspection per chunk | the semantic lists' and editing targets' patches, the page semantics' local route. In part: the semantic lists are a driver sequence over the realization's chunks, each paragraph's records held in its chunk numbered relative to it (a Note open at its ends by its number), handing on the open structures, figure, language and note number, the prefix counting its tags and language back from the chunk's end, notes numbered absolutely; the walk makes again the chunks the view made, one for one or as its range (a paragraph added, split, joined or removed), and later ones while what they are handed differs, and takes the rest by reference with their records, copying none, a mark's or a note body's letter among them; output reads them whole, an edit only the counts its chunks carry. The editing targets are held per chunk, one record relative to the chunk that captures share: a chunk the view (one for one or in its runs) or the proof kept holds its last record, or a moved copy where a Text in it was lowered again or is a note body's, a made one is captured as the full capture captures it, so a letter beside or in a note is taken, and a page's edit records compare a shared chunk by its bases. The editing index holds each page's line boxes in a page chunk relative to the page, a passed page taking the last index's chunk unread, and reads a target's first cell from its segments rather than a table over every target. The page semantics hold each page's signature in a page chunk, its pieces relative to the page, which a page whose items are the last page's moved takes by reference when the rest signs the same. Labels, margin labels and the placed headings, tables and figures are read per page, a page whose line chunk id, lines per flow and first paragraph (moved through the walk's runs) are the last capture's taking its items, and put together in source order. Open: those lists are still written whole per capture, O(labels and placed entries), and a page whose line chunk is made again (every page past the exact ones in a notes or table text in view) reads its lines; inspection by page chunk, after step 5; a capture still walks every exact page's lines for their extents and paragraph kinds but for pages a paragraph-local edit leaves on the same line chunk (taken whole by its id), so an Enter, a Backspace and any letter that is not paragraph-local (notes, tables) read every page; a range edit's later paragraphs read while a link, span or language reaches across; the targets' spine and a kept chunk's check of its Texts are per chunk, and readers that walk every target (the HTML writer's) still read them all; the page table page references read (`litryn_native_publication_page_table`) is built again each settle pass from every placed label, entry and field, sorted by label once: it should be a persistent sorted table updated from the pages whose view lists changed, so a letter changes no label's page and an Enter only those of labels on the pages after it, which needs pages as views (the chunks helper's step (d)) | records naming each other across chunks: a note and its mark, a link over two |
| 7. Serialization: the reply's directory over the page sequence, encoding the pages shown and asked for and the rest when idle | the copies of unit tables. In part: a story's bindings and edit targets units own their comparison values and are held by reference where equal, and one walk over its chunks for every unit's cuts and bases, so a letter writes only its own paragraph's snapshot units. A page holding no records (a pending page) whose retained page held none, with the same page and line boxes, takes that page's packet units without measuring or encoding a line, and a unit kept but written in place (an empty one) is held by reference, not copied; a pending page's lines are counted into the SVG pages a run at a time, unread. The reply's directory is a list of reference-counted segments cut where their units' entries hash to one value in sixteen, a stretch equal to the last list's being that very segment, and each page's body and packet stretches segments of their own, taken unread from the last list where the page's paint with its cuts, or its packet units, are the last publication's, the writer writing neither their bytes, pieces nor entries, and runs of known snapshot and source chunks taken as the last list's segments of their units, so the worker's transport sends a segment it sent as one run found by address, matching entries only in the segments that changed; the sections are their header and segments alone, which the live snapshot, the whole send, the transport and its verify copy read, a released packet unit given its bytes by its entry. The inspection packet holds no table over its pages: each page's head carries its bindings as differences from the page before, so an edit rewrites the packet's fixed head, its own page's units and at most the next page's head, a kept page's head made again from the retained one only where its bindings moved. A page's line boxes are one page box chunk the display makes and the inspection and editing index hold, so neither the packet nor the scene compares their boxes. The page table states its pages as runs of one state, so it is a few words whatever the page count. A request names the pages it asks for before its page shows them (its ask words), made exact besides the viewport's, and a selection makes exact its two ends' pages, not the pages between. Find counts its matches from the source index and the composition's lines and asks for a pending match's page alone when it is visited; a place no written mapping holds is searched for on the pages from the text before it to the text after it; Ctrl+End, Select All's ends, Show on Page, Page Up and Down, the arrows, a deletion and a press that waits ask for their page alone (the request's ask words, the reveal naming a pending place's page), and no key completes every page. Open: the pages left pending are encoded only when the browser asks for them, not when idle; the snapshot's other units (bindings, targets, contexts) are written and their segments found entry by entry, as are a page's whose paint or packet changed, and every story's chunks are still outlined; the producer still makes every page's packet and paint frame; every unit's references, each held unit touched by every holder (capture, segments, retention); the source chunks cut and kept again; every pending page's section | a page's state changing while its records do not |
| 8. The proof and flags removed; the driver the only route | `litryn_native_edit_records`, `_lines` and their flags. Which chunks an edit replaced is read from the authored update's change (`litryn_document_change`: its body splices, the nodes they replaced and moved, the bytes they changed), not proved, and the driver reading it is the one route. In part: the change holds the update's splices in order and apart, joining one that meets an earlier one, as many as the edits made, and the driver takes the whole list. Open: the composer, page semantics, hold and the snapshot chunk match still read the proof | none left uncovered by verify |
| 9. The source widget's projection and patch per edit | its whole projection and difference each edit. In part: an edit's projection is derived from the last one, the bytes about the change scanned again and the runs after it moved once a run starts where it did, its patch compared from that span outward, equal to the whole one under verify ([EDITOR_APP](EDITOR_APP.md#source-projection)). Text without CR or atoms shares the session snapshot after any BOM. Open: the session's bytes and any normalized text copied whole each edit, every run and atom after the edit moved | a run or atom whose bytes the scan did not reach |

**Memory at 256 pages:** the session holds 678 MB idle, and a letter's peak is 85 MB above that. The
records are most of it and stay as they are. The nodes add about 2 MB. A letter's allocation and peak
should fall to a few megabytes, which the [capacity requirement](EDITOR_PERFORMANCE.md#capacity) asks
of every edit; the last whole publication, kept beside a stopped one, goes with step 7.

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
