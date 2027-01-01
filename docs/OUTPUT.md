# Output

This contract owns what Litryn makes of a composed publication: inspection and editing geometry, the
text display and its outline paint, PDF and SVG output with preflight, and the evaluated preview.
The document model and composition are [PUBLISHING](PUBLISHING.md); edit authority is
[EDITING](EDITING.md).

- **One native paint.** Preview, PDF and SVG paint the same captured glyph, rule, shape and image
  order. The browser never shapes, measures or lays out document text, and its geometry never
  substitutes for native editing coordinates: no DOM caret, hidden shaped-text layer, nearest-path
  lookup, per-character division or browser-layout fallback. Rasterization is not a pixel-identity
  guarantee.
- **Inspection grants nothing.** Hits, regions, caret rectangles, paint records, provenance and
  navigator selection are read-only; mutation revalidates the current owner and its unique forward
  ([EDITING](EDITING.md#forwarded-editing)).
- **Page and body translation happen once**; absolute frame coordinates take no second one.
- **Staged.** An operational failure leaves caller outputs and retained frames untouched; a layout
  refusal supplies copied phase and location facts without a usable list.
- **No artificial limits** ([DEVELOPMENT](DEVELOPMENT.md#no-artificial-limits)): counts of pages,
  lines, clusters, glyphs, mappings, bytes, records and storage are debited and reported, never
  capped by the editor or the command; only the query [limits](#regions-indexes-and-queries) bound
  one operation. Provider, browser and Node memory is outside the project counter.

| Build flag (default OFF) | Adds | Requires |
| --- | --- | --- |
| `LITRYN_BUILD_TEXT_DISPLAY` | `native_inspection`, `native_edit` and their packet; `font_resources`, `text_display`, `text_layout`, `render_frame` and capture; with `LITRYN_BUILD_HARFBUZZ_ADAPTER`, `text_svg` (`font_opentype`, `font_outline`, the SVG and PDF writers) | `LITRYN_BUILD_GLYPH_GEOMETRY`; no Lua, filesystem or renderer |
| `LITRYN_BUILD_NATIVE_PUBLICATION` | The publication stack behind `litryn compile` | `LITRYN_BUILD_TEXT_DISPLAY`, `LITRYN_BUILD_HARFBUZZ_ADAPTER`, `LITRYN_BUILD_LUAJIT` |

`python3 tools/validate.py native_publication --build-dir build-native-publication` builds the chain
offline; [Standalone compile](VALIDATION.md#standalone-compile) is the walkthrough. The command's
baseline (12pt serif, en-US, leading 1.2em, 6pt after a paragraph) is host policy,
not a language default. `--evaluate` authorizes Lua; opening the output runs neither Lua nor
JavaScript.

## Inspection

### Ownership and preparation

`app/native_presentation` projects semantics and lays out the **same completed document result** in
one operation, checking both producers against one still-live materialized input (equal text or
caller IDs do not suffice) and a source excerpt against the evaluation source's exact object,
revision and length; detached queries never consult these checks. The render frame checks each
page's lines against the semantics' paragraphs by the paragraph range its line chunk holds, and the
mappings of the records the display's composition built against the semantic text, a piece taken
from an earlier composition holding records built from equal bytes (every mapping under verify).
It then owns a render frame
(display, immutable font bundle, evaluated companion), the inspection snapshot, an exact source copy
and complete HTML ([lifetimes](#capture-and-resources)); no query borrows a Lua state or source
piece.

The producer binds the font bundle actually used for shaping, metrics and outlines; a face ID proves
nothing. Packet loading compares source, evaluation, publication and resource identities with the
SVG and semantic manifest, the live association adding the native measure and page capacity:
producer association, not authentication of third-party packets.

`font_outline` bounds each glyph by its control points through the pinned HarfBuzz draw callbacks,
floored and ceiled in design units, then rounded outward to Q31.32 inches by checked integer
rational transforms; only x takes horizontal expansion, and y is inverted once. An empty outline
needs the [outline backend's](#outline-backend) proof; a failure or exhausted provider allowance
refuses the whole candidate.

### Regions, indexes and queries

`native_inspection` has no renderer, font, VM or source dependency and owns dense region and
contributor arrays. A contributor is a component by its number, one placement of a call
(`litryn_content_component`); which stands in which the texts' rows tell
([update transport](PUBLISHING.md#update-transport)). Regions (`litryn_inspection_region_kind`):

- **CELL** (1): an unsuppressed nonempty cluster's final horizontal interval by its page-local line
  block interval, positive in width, except an inline object's cluster that advances nothing
  (LANGUAGE "Anchored objects"): its zero-width cell keeps the object's edit authority at one place
  and point hits pass over it.
- **OUTLINE** (2): a glyph's transformed conservative hull, which may pass its advance.
- **BLANK** (3) and **GAP** (4): see [explicit editable geometry](#explicit-editable-geometry).

A turned line (LANGUAGE "Text on a path"; a turned table cell) has outline regions only, with an
upright cell's contributors and target: per cluster its unturned cell turned as its glyphs are
(`litryn_glyph_turn`, `turn_map.h`), bounded a unit outward, then its glyphs' hulls. A glyphless
cluster has no region; an empty turned line holds a read-only blank. The first region of a character
that stands for bytes that are no text, or that no font of the document holds, says so (`stands_in`),
wherever it is set and however often: the page marks them there.

Rectangles are `[left,right) × [top,bottom)`. Degenerate regions, suppressed clusters and empty
lines gain no minimum-width target; whitespace and holes in hulls are inspectable (no exact ink
claim). Overflow is not clipped: the host extends each page's viewport by its region bounds. A
cluster's contributors are its nearest components and ordinary text; mixed-origin ligatures and
combining clusters keep joint coverage; composition insertions are layout-generated and never borrow
a neighbouring call. A bounding tree in producer order (never assuming monotone x; a leaf bounds 16
regions, tested one by one) answers points. Where components show
(`litryn_native_inspection_coverage`), which a page shows
(`litryn_native_inspection_page_components`) and where on it a character stands in
(`litryn_native_inspection_stand_ins`) is read from the pages asked for, passing over a run of lines
that has only others. Answers stand in caller scratch with ascending IDs; no query allocates.

Only the inspection module hit-tests, from the packet. The editor worker builds `without_hits`
(`LITRYN_PUBLICATION_QUERIES_ELSEWHERE`): descriptors are validated but the tree is not built, so
hit and frame hit refuse (invalid argument) while every other query answers alike. `deferred` builds
it on first need (`litryn_native_inspection_prepare`; points, movement and word indexes,
`litryn_native_edit_prepare`) exactly as eagerly, admission checks still running at load; a failed
lazy build refuses only its query. `litryn compile`, which only makes files, has no descriptors at
all (`LITRYN_PUBLICATION_QUERIES_NONE`): its inspection tells the pages and their lines' boxes, and
no format reads more.

**Page chunks.** Regions and contributors live in page chunks
([PUBLISHING](PUBLISHING.md#proportionate-updates)) relative to the bases in the page's segment
(`litryn_inspection_segment`), a region exact within 128 inches of the page origin and one over an
inch wide or high keeping its box whole (`litryn_inspection_chunk_box`). Records are read by value
with numbers made global (`litryn_native_inspection_region`, `litryn_native_inspection_contributor`,
or `litryn_inspection_reader` in order in constant time); `litryn_native_inspection_get` returns a
view without record arrays. Capture stages at most `litryn_inspection_limits.part_regions` (65,536
by default) before cutting a part at the next region whose cluster passes every one staged.
`litryn_native_inspection_assemble` assembles the index from segments, validated as creation is,
holding a reference on each chunk. A page [proved the last capture's
moved](PUBLISHING.md#moved-pages-and-lines) references its chunks with moved bases when the allocator
outlives both (`litryn_live_native_policy.records_allocator`); otherwise it is built again. Capture, scene, reader
and chunks refuse past the representation widths. Verify captures cold and compares every record
through both indexes.

**Hits** union every matching region: its nearest components and whether ordinary text is there. The
page takes the outermost call about each (`texts.outermost`, `app/native_snapshot.js`). One with no
ordinary text selects that call; ordinary text only or no hit clears; several, or one and ordinary
text, expose candidates. The navigator descends explicitly; repeated placements stay distinct. A
call shows where the components in it do, and those of its notes' bodies, set apart from it
(`texts.shows`): region IDs page by page, labelling shared coverage, none for empty output; failure
preserves outputs. **Identity** (frame, resource namespace, evaluation, source ID, revision, length)
must match every query. Input inches are scaled by exactly 2^32, rounded to nearest with ties away
from zero, refused outside the signed range.

**Blank paper.** The editor asks `litryn_edit_pointer`, on a selection with a stop of the text it
is made in, whose regions alone then count (`src/native_pointer.c`; `litryn_edit_point` stays for
inspection and C parity oracles). Only where no region holds the point does it scan the page's for
a point inside the nearest rectangle: containing column first, then vertical and horizontal
distance, generated and read-only regions included, equal-distance different owners refused. The
complete hit and caret queries then run there; proximity creates no authority.

**Limits** are independent. The hosts fix none for records, storage or coverage; 8,000,000 visits a
query and 1,000 candidates bound one operation. Construction reports its visits; staging allocations
count as storage.

### Read-only Wasm and transport

`wasm/inspection` compiles the same query and packet sources into an isolated module with no
source-editing, runtime, shaping or font-loader export, filesystem or dynamic execution.
`litryn_inspection_abi_version` returns the reader's interface version, `LITRYN_INSPECTION_ABI` in
`app/inspection_abi.h`, its one source: the reader's assets record it as `abi` in
`litryn_inspection.json`, and the editor's build and server and the page's geometry adapter (built
with it) refuse a reader with another at load, never as a silent query refusal
(`tests/native_inspection_wasm.mjs` holds the reader and its assets to the header). Memory grows to
4 GB; scratch is sized to the larger of region and contributor counts.

An instance holds up to four live **generations**. Each successful load makes the next number, never
repeated (`litryn_inspection_generation`); every query names its generation and refuses unless it is
live; `litryn_inspection_retire(generation)` retires one. A retired publication packet's records
stay as the base of the next load of changed runs, answering nothing: one at a time, freed when a load
from it succeeds, first to give way when entries run out; a flat packet's is freed at once. The
editor keeps one instance a session, each frame bound to its generation, and replaces a trapping
module. JavaScript reacquires memory views after allocation and reads u64 exports as unsigned
BigInt.

### Flat packet (version 18)

Every query owner and validator sees this little-endian form, never a C struct dump: magic `LNI`,
version 18, `LE`; the total length; the six identity fields in the order above; the record counts
and framed flag; then pages, line boxes (framed only, one a line), regions, contributor IDs, edit
cells and a bend per turned cell. `src/native_inspection_packet.c` holds the offsets and record
sizes.

- **Page:** paper size, body edges, consumed flow extent, flags (SOURCE_PAGE 1, blank 2, overfull 4;
  others refuse). The body is positive inside the paper; without a source page it is the whole
  panel; a source page is overfull exactly when consumed extent passes body height. Blank cells span
  the body in uniform prose, the column when framed.
  `_litryn_inspection_page_box_field(page, field)` reads these.
- **Line box:** signed column bounds of positive area, page, reading ordinal, frame; page-major,
  ordinals a complete permutation. Variable page sizes need this mode. Cells stay vertically in
  their column (ink may overhang); blank and GAP horizontal admission uses it. Navigation sorts
  lines by ordinal, keeping visual order within a line; IDs stay paint-local. A column is never
  source evidence or a target.
- **Region:** bounds, page, line, cluster, contributors, kind, flags (ordinary 1, layout-generated 2,
  direct-source 4, no text 8), edit state, target (zero but for TARGET).

The decoder checks lengths, products and wasm32 narrowing before allocation; the constructor checks
IDs, consistency, contributor partition and rectangles. Unknown versions, kinds and flags refuse.
Edit cells require an edit-reader output, refused before allocation without one. Source strings stay
inert.

### Publication packet (version 23)

Publications travel as version 23: the same records, a unit for every page, every run of lines on it
and every line, each written so that it says the same wherever it stands and whatever the pages
before it count. An edit makes the units of the lines it changed and of their runs; a page put in or
taken away changes none of a run it moves. Little-endian, in order:

- **Identity and counts**, 168 bytes: magic (`LNI`, 23, `LE`), total length, the six identity
  fields, then pages, lines, clusters, components, regions, contributors, targets, cells, framed
  flag, bends, written texts, the frame of the first copy of a repeated text and how many written
  texts have notes.
- **Written texts:** per text what it counts (u32 lines, targets, navigation groups, components) and
  the frame of its first run; then per text with notes, u32 each, which it is and their first run's
  order, frame, target, group, component and logical start, in the text's own numbers.
- **A page's own unit:** the page box; u32 counts of lines, runs (none on a
  [pending](PUBLISHING.md#pending-pages) page) and listed copies; the copies as the written texts',
  but a copy's frame less the one after the last copy's; per run 72 bytes. A copy that counts nothing
  is not listed, and one without lines has no frame.
- **After it, for each of its runs:** a unit of an entry for each of its lines, then a unit of each
  line's records.

The publication's numbers go text by text, the written ones and then the copies page by page. A
**run** is lines of a page that one text reads one after another in one frame, its own or its notes',
so a page's texts and their notes move independently, and a note's lines stay a run while the lines
read before them are pending. The page's unit says whose it is (i32 less the last run of a written
text's, or u32 which of the page's copies), u32 lines, u32 whether they are the text's own (0) or its
notes' (1), and seven signed differences: the reading order of its first line, its frame, then the
smallest cluster, target, navigation group, component and logical start of its records. Each counts
from the largest reached before it: by the text's own runs, or by its notes' for a run of these, the
first of either from where its numbers start; the cluster, which goes through all texts as they are
painted, by the run before it. A number no record has differs by zero and leaves what was reached.
Differences are exact modulo 2^64; a reader refuses one that is not what the run's records have.

A line's entry holds its box when framed, the extent of its regions and cells (else its box), its
smallest cluster, target, group, component and logical start less its run's, and how many regions,
contributors, cells and bends it has. In its unit a region keeps its left and top less the extent's
and the extent's right and bottom less its own (modulo 2^64), u32 cluster (`0xffffffff` for none),
first contributor, count and target relative to the line's, and kind | flags<<8 | state<<16; a
contributor is a relative u32; a cell is u32 target, cluster, logical start, length, group and
flags, then bounds as a region's; a bend's place and anchor are less the extent's left and top. A
field past 32 bits refuses at encoding. The encoder's cap bounds the flat form's length, which both
sides compute from the counts, so both forms admit the same publications.

The packet's writer tells what a unit is made from before it reads a record
(`litryn_packet_writer_open`). A run's word says which boxes are its lines' and which parts of which
chunks hold their records, by the chunks' numbers in the session, and how these stand to one another
and on the page; a page's name is its own unit and its runs' words; a line's is the two numbers the
line tables of its chunks give its records. Of one name are the same units, in any publication of
the session. So the worker refers to those of every page, run and line that a page of its last
publication had (`app/page_packet.h`), whatever page that was and however many the text now takes, and
host and browser neither receive nor hash their bytes. A page's own unit is always made. The runs are
those the inspection's rows list (`litryn_page_rows`); their numbers come from the segments' extents,
or the extent of the slice on each side of a run that ends within one, so no record is read of a
page whose name is known. Verify makes every unit and refuses a taken one that differs.

`src/native_packet_pages.c` writes this form and `src/native_packet_reader.c` reads it. The flat
packet, which stands for one publication only, is the oracle: what is read encodes as the flat
packet of what was written, and again as the same units (`tests/packet_page_checks.h`);
`flatPacket` in `tests/native_packet_oracle.mjs` rebuilds the flat bytes by these rules independently
of the producer.

### Loads of changed runs

The frame accepts packet units from verified sections once at installation. It keeps their byte
views and derives the runs' places and unit keys together. Only that reader's packet object may
supply keys for reuse. An unrecognized unit layout takes the full import.

`litryn_inspection_load` reads a publication packet a run of lines at a time. With a base, the last
generation the module loaded, live or retired, the frame names for each run the base's that had the
very same units, by their keys, and leaves their bytes out: it is looked for where the last one was
found, one run on, then by the keys of its own unit and its last line's (`litrynTakenRuns`,
`app/native_packet.js`). The pages' own units always travel. A run taken shares that run's chunks,
its numbers counted from where its page's unit says they start; any other is read and checked as the
flat decoder checks a packet, a segment of its own. So under a header that shows its page's number a
page put in has the reader read the header's lines on the pages after it and none of their text. A
complete packet is the same read with no run taken, and a refusal loads that. What is read is, field
for field, the complete packet's (`taken_run_checks`, `tests/editor_publication_reuse.mjs`).
`#reader-verify=1` on a fresh launch URL imports each load with taken runs completely as another
generation and refuses any difference.

### Browser and live lifecycle

SVG `getScreenCTM()` converts client coordinates to page space (finite invertible transforms only);
C receives inches; DOM nodes identify only the page; highlights are noninteractive overlays. The
transcript and source inspector are read-only; the outline surface has no text selection or full
accessibility tree.

A kept SVG page may take a new reader: the candidate imports as a new generation, validates every
page association and binds to retained paint only after exact producer payload and resource
comparison, old handlers aborting first. The displayed generation answers until an edit commits or
adoption retires it; staging and adoption are
[EDITOR_APP](EDITOR_APP.md#adoption-and-presentation)'s and
[TEXT_COMPOSITION](TEXT_COMPOSITION.md#owned-presentation-reuse)'s. A failed candidate is discarded
and reported (**The pages could not be shown**) until the next publication, Retry or a reload, never
a partly usable frame. Every editor frame loads the frame shell (`artifact/0/0/shell.html`, the same
at every publication's address: the publication shell's scripts and styles with no page), and its
installer paints every publication, a new frame's first one included, from its sections against
the base the page holds: one way to paint a page and one transfer of it, so after a reload its glyph
runs are drawn and its glyphs, page lines (the Pages thumbnails) and frame runs and paints (Layers)
answer as after any installation. A publication page read whole (`index.html`) builds its own
preview. Retirement clears handles, highlights and every entry point, initialization
in flight included; a stale frame stays as paint that inspects nothing. GETs, clicks, the navigator,
repaint and resize never evaluate, shape, extract outlines or write files.

The page checks canonical base64 and the decoded size before allocating and releases the string
after import. An editor-staged page's `#snapshot` names the publication (`complete: false`); a cold
artifact holds it whole. Packet bytes travel as `native-sections-v2` units per page keyed by digest,
in standalone HTML as base64 ([PUBLISHING](PUBLISHING.md#update-transport)).

### Forwarding targets and story admission

The reader returns edit state and target apart from candidates. Permission comes from the checked
`forward_targets` capture ([EDITING](EDITING.md#forwarded-editing)): only identical eligible targets
across every matching region yield TARGET; other states grant nothing. A DIRECT_STORY region
(authored story text, persistent blanks) has the ordinary and direct-source flags, no contributors
and one independently admitted target, never a fabricated component or forward, and never outranks
another contributor. GAP keeps its unique forward proof; native mutation reacquires the tagged
session authority.

### Explicit editable geometry

The read-only `native_edit` owner travels in the same packet. A cell holds target, page, line,
cluster, logical start and length, bounds, flags and an opaque navigation group, one non-sentinel
group a target. Two edge slots a cell form the stop namespace; suppressed slots refuse, and a
suppressed cell's cluster has no region but layout-generated ones, or its ligature's letters'.
Decoding checks associations with inspection, nonoverlapping per-target intervals and every product
before publishing both owners. Text cells without a region have no width. They hold a character
that shows nothing at the start of a paragraph or after a hard break, or a space a soft wrap hangs
at a line's end. A soft hyphen at one of those starts keeps both stops even when it shows a
hyphen. The generated paint has no target or contributors. Its region must still match the
cell's page, line, cluster and bounds, including the turn of a rotated cell.
Exact source carets live only in the session's capture.

Flags (`src/native_inspection_packet.c`) mark RTL, suppression, kind, a GAP's right edge, word
annotations at start and end (NONE, WORD_START, WORD_END, BOTH), `bent`, `continuation`,
`continued`, `opening`, `joined_before`, `joined_after`, [selection units](#selection-units) and
`paragraph_start` (the cell starts its paragraph); other bits refuse. Kinds (`litryn_native_edit_cell_kind`):

- **TEXT_CLUSTER** (0).
- **BLANK_PARAGRAPH** (1): a `\blankline` paragraph's line: no cluster, zero length, full measure,
  one even stop at the line's origin (centred with the paragraph). A point returns it, and a range
  starting there holds it; a collapsed range has no highlight; adjacency returns NONE.
- **VACANT_GAP** (2): zero length, no cluster, RTL or suppression, a flag marking its right edge. A
  positive rectangle has a GAP region in TARGET state; a zero-width one serves relocation only. GAP
  queries never cross targets; authority needs zero-child supplied Content.
- **SOURCE_BREAK** (3): an authored hard break with no paint: suppressed, no cluster, nonzero
  length, zero width, right before a Text or HARDLINE cell of its target, group, line and bounds. It
  covers ranges and is never a hit, caret, stop or highlight.
- **HARDLINE** (4): a composed empty line inside Text, from the line's origin to the body's or
  column's right, its even stop only, the whole box clickable; never in generated or repeated
  output. Its preceding break keeps its coverage, so ranges cannot skip it.

Inline maths broken across lines has a `continuation` cell on each line: the `opening` one holds the
formula's start stop and the object's own cell is `continued`, with only its end stop.

One C implementation answers point-to-stop, same-group ranges, logical adjacency and visual movement
(`litryn_edit_move`, exact signed preferred x) from bounded indexes, without allocation or source,
font or layout access. A horizontal press moves one visible position (co-located affinities resolve
to `after`, a boundary at a soft line end to the next line's start); carets cross into adjacent Text
or blanks of their group and move vertically along its lines; other ties refuse. Blanks may lie
inside a range and end one; GAP cells and other groups never contribute. The cells of a text share no
part of it, so a range between two texts is proved by the two cells it ends at, whatever lies between
(`litryn_native_edit_range_stands`). What a range covers is asked for a page at a time
(`litryn_native_edit_highlight`): cells of a line that touch or overlap are one rectangle in their
frame's coordinates, whatever their order in the text, and a gap between them stays one. The caller
supplies a vector for the result and its allocator for sorting. After locating that page the reader
walks only its chunks. For an entire selected line that fits one rectangle it reads the line
table alone. Gaps, turned letters and partial lines can require its cells.
JavaScript supplies only transformed input and opaque IDs and stops. Eligibility, bidi and
relocation are [EDITING](EDITING.md#stops)'s. Spacing, expansion, tracking, optical origins and
generated U+2010 marks arrive as final positions and provenance, never source settings. Preedit adds
no cell or paint; only the native caret rectangle positions the input surface
([EDITING](EDITING.md#word-movement-and-committed-input)).

### Turned cells

A turned line's cells keep unturned geometry, so ranges, adjacency, word moves and Left and Right
read them upright, along the path. Each carries a bend (`litryn_native_edit_bend`): its glyphs' axes
and its anchor's place, as glyph geometry used. Bends are kept only on pages with a turned cell; a
turned line is never signed or moved.

- `litryn_native_edit_stop_ends` turns a caret; in a highlight each turned cell is a polygon by
  itself.
- A point is in a turned cell only inside its quadrilateral (signed 128-bit cross products), its
  nearer edge along the turned block axis; at a shared boundary the earlier cluster's end wins.
- A turned cell's first region equals its turned bounds (`litryn_turn_bounds`), checked at decoding.
  An empty turned line has one caret and an outline region with no cluster, which a click takes; Up
  and Down use the unturned x.

### Clusters and graphemes

The caret stands at every grapheme boundary and every border between texts
([EDITING](EDITING.md#unicode-boundaries)), whatever glyphs the face draws there. A cluster holding
several graphemes (a ligature) or several texts is cut at each by one rule (`litryn_cluster_cut`,
`src/cluster_parts.c`): the graphemes that show something share its box evenly, from the right in
right-to-left text, the texts of one grapheme sharing its part, and one that shows nothing (the soft
hyphen of `of\-fice`) has no width. Each part is a cell, and each text of the cluster has a region
over its parts, so a point is one grapheme's of one text and a range highlights the letters it
holds. A cluster holding anything but text, or too narrow to share, stays whole. The face's own
caret places in a ligature are not read ([ROADMAP](ROADMAP.md#caret-places-of-a-ligature)).
`tests/editor_letters_browser.mjs` proves it with real keys and clicks.

A grapheme shaped as several clusters or lying in several texts is a cell per cluster and text, side
by side, the cell before each junction `joined_after` and the one after `joined_before`, with no
stop or word edge there. The index checks each joined side faces its partner (line, group,
direction, bend); adjacency walks over pieces, and a point lands at the nearer edge of the whole.

### Selection units

`litryn_edit_word_move` uses a word-stop index, O(log W + ties), same-target Text stops only;
alternate valid word annotations, the producer's to certify, are not corruption.
`litryn_edit_line_edge` (Home, End) reads the group index's lines: a physical line is every
placement of the group on it (inline pictures and maths included; a stretch beside a wrap and a
turned line each their own), Home its least position, End its greatest.

The [editor's units](EDITOR_APP.md#selection-by-unit) come from here. Capture gives each text cell
the default Unicode 18 sentence boundaries (UAX #29, untailored) of its paragraph at its ends and
whether it is the paragraph's first or last cell, where a sentence begins or ends too: no text of
the paragraph lies beyond it, cut off by its frame or on a page still pending. An edit's capture
reads the words and sentences of the lines it makes and, of the lines it takes from the last one,
those near either end of a run of them, as far as a rule of UAX #29 reads on
(`litryn_unicode_word_around`, `litryn_unicode_sentence_around`): no more in a long paragraph than
in a short one. `litryn_edit_unit(stop, unit)`
(`litryn_native_edit_unit_range`) answers the word (0), sentence (1) or paragraph (2): a word keeps
to its target (broken across lines, it is one), a sentence or paragraph crosses targets; generated
text is never selected. `litryn_edit_paragraph_step` gives Ctrl+Down and Ctrl+Up,
`litryn_edit_text_edge` a text's first or last stop for Ctrl+Home, Ctrl+End and Ctrl+A, an empty
paragraph a place to each; `litryn_edit_target_place` the
stop at a logical position of a target, for a press that waits for an edit. Each is O(unit + log n) charged
visits without allocation.

Oracles: `tests/native_inspection_wasm.mjs`, `tests/native_edit_wasm.mjs`,
`tests/native_packet_replay_wasm.mjs` (real-font first queries across two modules); native tests
fail every allocation of a lazy build and compare each deferred answer with the eager one.

## Text display and outlines

### Capture and resources

A font bundle owns copied bytes and descriptors (`font_resources.h`), which the OpenType adapter
validates against the bytes, under a caller-issued, never reused namespace of dense one-based IDs; a
face value names a resource and a variable face's instance. A face may have a number besides, for
bundles whose glyphs one document shows ([Outline backend](#outline-backend)). Monochrome `glyf`,
CFF and CFF2 are admitted, colour and bitmap glyphs refused ([LANGUAGE](LANGUAGE.md#font), 3250).
Missing coverage refuses through the per-grapheme resolver, with no system discovery or paint
fallback.

Glyph geometry and the display share the same [run records](PUBLISHING.md#run-records-and-page-views).
A display holds the font bundle. Capture reads the composition, retained runs and page placements
without selecting fonts, shaping text, measuring, parsing or running Lua. Its page directory holds
ranges of runs, their number bases and styles. The PDF, SVG and facts writers use a
`litryn_text_display_records_reader` for nearby clusters, draws and styles. It keeps the current
line and looks up a new one only when a record falls outside it. Individual records remain
available through `litryn_text_display_page_cluster`, `_page_draw` and the global `_cluster_at`,
`_draw_at` and `_style_at`.
The merged view for SVG and PDF puts the pieces in paint order. Overlapping glyphs keep that
order. A repeated line takes its own displacement. Verification compares the placed records with
the composition, font resources and paint inputs on each exact page.

Coordinates are signed Q31.32 inches, +x right, +y down. A draw keeps its exact semantic and
materialized (possibly zero) sizes and a horizontal outline ratio, which scales outline x about its
origin only. Positions are not sorted or clamped; protrusion alone is metadata; an explicit fitting
policy applies one line-origin offset before page translation. Composition follows the document's
policy, else `litryn_composition_defaults`
([TEXT_COMPOSITION](TEXT_COMPOSITION.md#settings-and-defaults)); a build without the optimizer keeps
the line composer for unframed text and refuses frame flow. Bidi levels stay on clusters as layout
facts.

**Pages.** Without a source page, width is the line measure and height each page's consumed extent.
With one, layout uses the body and capture owns a page box a page, translating once; paper keeps its
size, never redefined by flow or ink. A framed display records `framed`, `overset`, a
source-to-paint line permutation, each line's column and reading ordinal, each page's paper and
margins, and each line's frame. `litryn_text_display_line_frame` reads that frame from the flow
placement. Capture includes only placed mappings. An unplaced suffix keeps its bytes with no glyph,
region or authority. A `\blankline` paragraph is one strut-only line with no draw.

`render_frame` takes the display and evaluated view on success only, checking their common producer,
publication, associations and display bytes. Cluster ranges index the companion; no glyph or
contributor union is an editable span. After capture the layout chain and font provider may die;
after construction source, syntax, results and font buffers may. Reference counts are not atomic.
Repaint uses only the frame.

### Outline backend

`text_svg` draws through the pinned HarfBuzz 14.5.0 interface from the frame's bytes, each face and
glyph once into a bounded index, no glyph ID read as Unicode; callbacks emit validated paths with
nonzero fill; a variable instance draws through its own HarfBuzz font. The pinned TrueType drawer
can succeed with no callbacks after allocation failure, so zero callbacks need independent evidence
(`litryn_font_opentype_empty`). A false draw, invalid glyph, nonempty zero-callback draw, exceeded
cumulative provider budget or sticky failure refuses the artifact. This is not a hostile-font
sandbox.

A glyph's transform is `translate(origin) * scale(size/UPEM * horizontal_ratio, -size/UPEM)`; a
glyph turned on a path, with unit direction (tx, ty), takes
`matrix(s·h·tx, s·h·ty, s·ty, −s·tx, x, y)` (s = size/UPEM, h the expansion ratio). Outlines are
named `g` and face × 2³² + glyph, a variable instance `v` and its instance code (TYPESETTING:
face-value bits 32 to 55; bits from 56 name no outline), so an unchanged page's SVG stays
byte-identical. PDF shows glyphs in their [fonts](#pdf-fonts).

The face there is its place in the document's bundle, but in an editor's publication the number the
session gave it (`litryn_font_resource.number`), one through all the bundles of the session: a page
left pending is still drawn in the faces it was painted with when the document's are others. The
base faces are 1, 2, …, the release's stand after them by their places in the catalogue, then its
maths face; a declared face has a number made of its file's digest and index, the next free one
where another face has it. The publication holds the bundles a pending page draws from.

Standalone SVG writes a `<use>` per glyph with a `data-draw="3 …"` tuple of its exact decimal draw
fields (`src/text_svg.c`): line, face, glyph, position, sizes, UPEM, expansion, logical interval,
then a turned glyph's direction and any shear; line, cluster and logical start are relative to their
run: in a publication a frame's draws on the page, but each line of a table row repeated there alone;
else the page. An editor page section's `data-frames="paint:glyphs:rules …"` gives one run per frame.
These are diagnostics, never authority.

### Glyph runs

The editor's publications write each maximal run of glyphs on a page (ended by a graphic, scope
boundary, rule or page end) as one `<g data-lines="…" data-glyphs="…"/>` of whole lines; proofs, PDF
and standalone HTML keep one `<use>` a glyph.

`data-lines` holds each line's header (line, smallest x and y, smallest cluster and logical start,
relative to its run: its frame's text or notes there, or in a repeated table row the line itself),
`data-glyphs` per line its glyphs' records relative to the header: the tuple's fields and the colour
(zero black, else COLOR_SET | 0xRRGGBB), a field equal to the previous glyph's left empty and trailing
empties dropped; then, where present, a turn, a stroke and a gradient. `src/text_svg.c` (`glyph_run`)
writes and `app/native_presentation_reuse.js` reads the separators and field order.

- **Turned:** the inline axis (a, b) and, where the block axis (c, d) is not (-b, a) (skew, ribbon),
  the shear (c + b, d - a), written wherever they change. Vertical scale v or slant (LANGUAGE "Named
  styles") is the draw style's `lean`, block axis (-tan(slant)·v, v), written as a shear;
  `litryn_text_draw_style_matrix` serves SVG, the PDF `cm`, hulls and the editor alike. A leaning
  glyph is upright for editing.
- **Stroked** ([text strokes](#text-strokes)): width in layout units, colour and join.
- **Gradient** ([gradient text](#gradient-text)): the shade's place in the element's
  `data-gradients`, its shades in first-use order, each its form, geometry in page inches and stops.
  Such a line is always formatted, never copied or compared.

The matrix `matrix(sx a, sx b, -sy c, -sy d, x, y)` is computed by the reader; the writer bounds it
too, so the same glyphs refuse in both forms. A line whose records are those of one written before
is the same text under another header, written as it was (verify formats it again), and
parsed once. Its header and extent, relative to its first glyph, are kept with its text, so the
writer reads a moved line's first glyph alone: its header is that glyph's place less the kept
offsets, and its extent bounds every glyph's place for the writer's refusal (verify reads every
glyph and requires the same). Run bases, the shade list and frame glyph counts share the
same line heads. A line with no glyphs has no head but still contributes its painted rules to the
frame. The editor paints a run on one canvas
([TEXT_COMPOSITION](TEXT_COMPOSITION.md#owned-presentation-reuse)); `tests/native_paint_reuse.mjs`
and `tests/native_svg_oracle.mjs` decode exactly this grammar.

The outlines are defined once each, by face and glyph in ascending order. Which glyphs a page
draws comes from the merged first-use lists of its runs when every piece covers a complete
draw array with a list. A partial piece or a face without a list requires individual draws. Verification walks individual draws and requires the same glyphs.

### Strike rules

What lines of text are drawn in is read where they stand (`src/text_decorations.h`): the struck,
underlined and overlined pieces, colours, written lines and strokes of the chunks that hold them, as
sorted, disjoint logical byte intervals. A line asks for its own when it is painted, and what is
held is what was asked for last, with what was read before it of the same paragraph where it goes on
from there, so an edit reads those of the lines it draws, never the whole text or all of a long
paragraph. Capture reads no typography. A cluster is struck when one interval covers all its bytes;
a generated insertion follows the byte before its break; suppressed and empty clusters are skipped.
Adjacent struck clusters on a line sharing face, materialized size and UPEM form one
`litryn_text_rule`. Shaping keys exclude decoration, so glyphs are identical with and without it.

The stroke comes from the face: OS/2 `yStrikeoutPosition` (top above the baseline) and
`yStrikeoutSize`; an underline hangs from post `underlinePosition` in `underlineThickness`; an
overline stands on the ascender. Missing values use HarfBuzz's fallback (half the ascender; an
eighteenth of an em below the baseline; an eighteenth thick). Position floors and thickness rounds
up, so no stroke vanishes. SVG writes
`<path data-rule="1 line face left top right bottom" d="M … Z" pointer-events="none"/>` after its
line's last glyph (`line` counted on its page), PDF `left top width height re f` at the same point;
the validator admits only that form, and a rule ends a glyph run, so a changed rule repaints its
page.

[Skipping ink](TEXT_COMPOSITION.md#underlines-and-overlines-skip-ink) is one function shared by SVG,
PDF and the effect raster (`rule_keep` in `src/text_svg.c`), glyph outlines with SVG decorations'
intercepts (`litryn_text_svg_band_reach`, shared with `app/native_scene_drawing.c`); each part is
its own element and `re`, and the raster's outline (`litryn_text_svg_rule_outline`) holds a box a
part. A glyph's outline is read once for each band it meets (`ink_crossings`, within the output's
storage), however often it stands there, and a line's gaps once for all rules in one band. A rule is
whole under `LITRYN_TEXT_RULE_WHOLE`, written for `skip: false` (`LITRYN_TYPOGRAPHY_LINE_WHOLE`),
the scripts that keep it whole and every rule of maths. The band is the rule's as inked, its text's
pen included, and a stroked glyph's ink reaches half its pen past its outline; each gap is as wide
as the band is thick on either side of that ink, to where the part's own stroke ends. Nothing a gap
leaves is drawn that is shorter than 0.15 em, its pen included, between two of them or at the line's
own start or end, whether one rule or several (another face, size or colour) stand there. A line no
glyph meets is drawn however short it is.

A written line is a span of its kind (`litryn_run_spans.decorations`) with its paint (a colour, the
text's, or a gradient), width, offset and dash; the face's line in the text's colour has none. Its
width replaces the face's thickness, about the face's centre or the offset below the baseline. A
dashed run is a rule per dash from its left edge (an odd list read twice, the last cut at the run's
end); dashes and bent pieces beyond one a run count against the caller's storage quota as a rule
each (else a limit), so tiny dashes are bounded work and no count is fixed. Signatures and equality include spans, so a changed line is never reused. A rule in a
gradient (`litryn_text_rule.gradient`) spans the text's frame, shaded through a clip in PDF and
filled from the page's definition in SVG. A rule on a line turned as one block carries its turn
(`litryn_text_rule.axes`, `place`, `anchor`); on a bent line each rule or dash is a piece per inked
cluster with its turn and `bent`, and meeting pieces (`litryn_text_rule_joins`) are one outline
whose shared edges take their turned images' mean (rounded toward negative infinity).

### Text strokes

A `text-stroke` reaches capture as span list `strokes`: colour resolved by layout (never zero), ink
(overprinting for `stroke` or `both`), width (an em part of the run's size, materialized once, 1pt
unwritten) and join, one pen (`litryn_text_pen`) in each glyph's draw style and so in the comparison
of two pages. The same pen stands on the rules of the text (`litryn_text_rule.pen`), knocking out:
`cluster_rule` (`src/run_rules.c`) alone decides which, those without a width of their own, and a
maths rule takes it too. A rule's outline is filled and stroked at once: `stroke` and `stroke-width`
(and `data-stroke-ink`) on its SVG element, `B` in PDF, a stroke item of the same outline in effects.
The pen is a page-space width
whatever the glyph's expansion or turn: each writer strokes the outline through the glyph's matrix
in page coordinates. PDF strokes the glyph (render mode 2, [PDF fonts](#pdf-fonts)) at miter limit
4, in the overprint state when it overprints; SVG writes a `path[data-text-stroke]`; the canvas strokes
`Path2D.addPath` and grows ink boxes by the pen. Effects cover the stroke
([PUBLISHING](PUBLISHING.md#processing-order)). Bounds and selection read the outline.

### Gradient text

Typography resolves a gradient colour once per style into the result's table
(`litryn_typography_gradient_at`); its colour and ink are the first stop's. Capture copies the table
into the view (`gradients`), compared by content; a publication concatenates its parts' tables. The
gradient spans the line's frame (a shaped frame's outline bounds), given by the scene
(`litryn_text_svg_line.box`), so frame fill and text share one span. PDF clips to each glyph's
shown glyphs (render mode 7) and shades them (`/tgN`); SVG fills a `path[data-text-gradient]` over an unfilled `<use>`; the
canvas uses a `CanvasGradient`.

### Drawn graphics

Paint records (`data-graphic`): a rectangle's fill (0), a line (1), a filled outline (2: an
ellipse's cubics, a rounded rectangle, at most ten segments in the record; a drawn outline's rings;
a path) and a stroked outline (3), following its fill. A box stroked by edge has a kind 3 record per
run of alike edges (at most four segments). A frame's fill and stroke come before its text under
their own source. A path's record is translated by its origin; its right and bottom bound nothing.
Strokes take width, cap, join, an outline's miter limit (4 unwritten) and its dashes; a `via` curve
is `Q` in SVG and its cubic elevation `c` in PDF. SVG refuses a rectangle or line collapsing under
nine decimals. Scene paint merges page tree order with text lines, blank frames included. The
browser keeps an equal mixed page and replaces a changed one; the glyph splice is for text-only
pages.

### Bounds and failures

Resource creation checks faces, bytes and storage before allocation. Capture bounds pages, lines,
clusters, glyphs, mappings, bytes and storage with dense allocations; layout admits its counts
before shaping and bounds nominal page stepping (ceil(extent / capacity)) before pagination. SVG
bounds faces, font bytes, unique outlines, segments, provider work, output and growth, with no libc
sort, input-sized stack, ancestry copy or per-glyph source scan. The command writes a temporary file
and renames it only on success, refusing source-alias destinations; it never edits source or reopens
fonts for paint, and its random nonzero tokens identify one invocation.

## PDF

### Preflight and proof

The scene owner writes PDF 1.7 vector proof from the same order as SVG, composing, mutating and
authorizing nothing. The live session checks explicit trust and the exact adopted
complete-publication identity. Preflight reports overset and unplaced stories, repeated text
included; any blocks both proofs. Preflight and every export ask one question about the
document's problems, whether Problems lists an error: preflight reports it on the first story (a
document of pages without text has none to report it on), and an export not asked to write the
document with its problems refuses it. Staged, selected-story, stale or failed-current publications
refuse; a same-revision candidate does not retire the adopted result. Queries never adopt, run Lua,
acknowledge a save or change source or history: the [pages left
pending](PUBLISHING.md#pending-pages) are composed for the query alone, some at a time, and let go.
Unavailable composition never passes. The
wire, the SDK and the editor expose these, the editor refusing late results. The headless host's
file staging is [PUBLISHING_SDK](PUBLISHING_SDK.md#headless-checked-automation)'s.

**Editor.** File → Export… groups the files by who receives them: a reader or printer (PDF), a print
shop (PDF/X-4), an e-reader or a web site (EPUB, HTML), one page as a picture (SVG) and another
Litryn user (the project, the source). It names the stories without room as it opens, as the shown
pages have them, and says beside a button why its file cannot be made: PDF/X-4 without the CMYK
profile, every file of the pages before trust, without a page or while Show has one story. What a
press answers stands under the sections, and no answer moves a button.

**Warnings** never block; a ready graph lists them located in source order
(`litryn_publishing_view.warnings`): [LANGUAGE](LANGUAGE.md)'s (4001, 4002, 4006, 4040 to 4043,
4047, 4061, 4067, 4600, 4601), a frame past its page's bleed or slug (4003), a frame with no text (4004), an object wholly past
them (4005), a word
list not supplied (4066), a placed PNG, JPEG or TIFF printing under 150 pixels per inch along an
axis through every group's map (4015, once a file at its lowest placement,
`litryn_native_scene_image_uses`) and PDF/X-4's 4020. Libraries and included files warn in their own
build; composition warns of at most 16 runs. The session lists each warning as a problem coded
4000 (`LITRYN_PUBLISHING_WARNING_BASE`) plus the kind; `litryn compile` prints
`FILE:LINE:COL: warning: …` and exits as without them. A frame with no owner is refused
(`LITRYN_PUBLISHING_HINT_FRAME_OWNER`).

**Boxes.** Paper is TrimBox; each edge's bleed (merged from document, paginate and page, LANGUAGE
§7) extends BleedBox; MediaBox and CropBox reach the farther of bleed and `slug:`. Paper colour
(`\document(paper-color:)`) paints only under preview pages. Bleed and slug never affect composition;
unrepresentable bounds refuse export only. Images are straight alpha with a soft mask where not
opaque; a placed image is never interpolated, an effect's soft mask is except in PDF/X-4. No codec,
colour management, font discovery or retypesetting is involved.

Oracles: an independent recorder of every page element, resource and transform; the browser client's
witness of exact PDF and SVG bytes across LuaJIT and browser PUC in Chrome and Firefox.

### Print colour

Each colour carries its ink beside the sRGB preview ([PUBLISHING](PUBLISHING.md#shared-values)). PDF
paints the ink; SVG and HTML show the preview and record each ink as `data-ink` and overprint as
`data-overprint="1"`, outside glyph runs.

| Colour | PDF | Preview, rounded half up |
| --- | --- | --- |
| sRGB | DeviceRGB `rg`/`RG` | itself |
| grey | DeviceGray `g`/`G` at one less its share | 255 (1 − share) |
| CMYK | DeviceCMYK `k`/`K` | 255 (1 − c)(1 − k), and so on |
| Lab | `/lab`, `[/Lab << /WhitePoint [.9642 1 .8249] /Range [-128 127 -128 127] >>]`, `scn` | below |
| spot | `/spN`, `[/Separation /Name <CMYK> <<FunctionType 2, C0 no ink, C1 fallback>>]` | fallback × tint |
| registration | `/all`, `[/Separation /All <CMYK> <<… C1 [1 1 1 1]>>]` | every ink at its tint |

Uncoloured text is the built-in `black`, K100, and overprints its fill: a run is painted under `/ov`
`<< /OP true /op true /OPM 1 >>`; its rules, K100 records, sRGB black and tints of black knock out.
Text's `overprint:` folds into the run's ink (`LITRYN_INK_OVERPRINT` for `fill`, `both`;
`LITRYN_INK_KNOCKOUT` for `none`, `stroke`), read by one predicate (`text_overprints`); a text
stroke carries its own ink. A shape's `overprint:` puts that record and its arrowheads under `/ov`
inside its own `q … Q`; knock-out is never inherited. A shading is in its stops' one space; a spot's
tint t of fallback (c, m, y, k) is exactly (t c, t m, t y, t k).

A spot ink's N, in `/spN`, `data-ink` and the facts, is its place in the document's list, looked up
where it is written: a colour names its ink by content
([PUBLISHING](PUBLISHING.md#shared-values), `litryn_spot_digest`), so an edit that adds or removes an
ink changes no kept colour, and a page's paint is kept only while that list is the same.

A CMYK profile is embedded once, unchanged, `/N 4` `/Alternate /DeviceCMYK`, as the `/GTS_PDFX`
output intent characterising DeviceCMYK, where CMYK, black, spot fallbacks and CMYK shadings stay
for overprint (ISO 32000-1 8.6.7). It is a project file located as a font is (3074 for its path),
whose ICC header size is the file's, with signature `acsp` and space `CMYK` (3076). The ordinary PDF
names no PDF/X version.

Transparency blends in one space (`pdf_blend_space`): DeviceCMYK with a profile, else DeviceRGB, as
SVG and the preview do. A blending page, and each isolated group for an opacity, mask, blend or
clipped blend, is a group in that space over white paper, except a blurred shadow's or glow's fill
group, which blends in its parent's. Without a profile, inks inside a blend become RGB there.

The preview is integer arithmetic (`src/ink.h`), equal on every host and in Wasm, without colour
management, Lab going through XYZ under D50 and the Bradford-adapted sRGB matrix. It is not a proof
of print. Facts record spot inks, the profile's bytes and every non-sRGB ink and overprint.

### PDF fonts

Text is shown in the faces it was set in (`src/text_svg_pdf_fonts.c`). Each face value a shown
glyph is drawn in, its resource and variable instance, is one font, embedded as a subset by the
pinned HarfBuzz subsetter ([TYPESETTING](TYPESETTING.md)): the glyphs shown, a variable face pinned
to its instance; layout, hinting, colour, bitmap and `cmap` tables dropped; a face whose OS/2
`fsType` forbids subsetting embedded whole. A TrueType program is a `CIDFontType2` (`/FontFile2`,
`/CIDToGIDMap /Identity`), a CFF one (CFF2 written as CID-keyed CFF) a `CIDFontType0`
(`/FontFile3 /CIDFontType0C`), under a `Type0` font with `/Identity-H`: a two-byte code is a glyph
of the subset. Its name is six capitals from the program's digest, `+` and the PostScript name; its
descriptor reads the subset's `head`, `post`, `OS/2` and `hhea`. Equal input writes equal bytes.

The display's clusters partition the draws in paint order. The font plan reads each cluster
once, assigns its text to a glyph and computes the width from that same record. A draw already
names its cluster. The tables that intern texts, fonts, glyphs and readings hold 32-bit indices
under the same limits as the display records they name.

- **Width:** a reader finds words by the boxes widths give glyphs, so a glyph that reads as text is
  as wide as from where it stands to its cluster's right edge, kerning and tracking included, in
  millionths of an em; a space keeps the font's width. A glyph read as more than one text or width
  (a kerned letter, a space that is also an object's U+FFFC) takes the same code in another variant
  of the font: a `Type0` and descendant of its own, with its own `/W` and ToUnicode, sharing the
  descriptor and program.
- **Position:** `Tf` sets the materialized size, `Tz` a glyph's expansion (100 × its ratio), and a
  line's `Tm` its first glyph's origin and axes (turn, slant and vertical scale as
  `litryn_text_draw_style_matrix` gives them). Each later glyph is moved from where the widths leave
  the pen by a `TJ` adjustment in millionths of an em, one millionth left to the next move, so it
  stands within two millionths of an em of its place; off the baseline (scripts, maths) by `Ts`. Spacing, tracking and
  justification are those moves and expansion is `Tz` alone, never folded together. A turned
  cluster (a path, a ribbon, a turned cell) takes its own `Tm`. A `TJ` array holds adjustments
  and strings of glyph codes. The writer emits delimiters only when entering or leaving the
  array or changing between an adjustment and a string.
- **Unicode:** ToUnicode maps a code to its cluster's text, on the glyph standing at the cluster's
  left (a ligature reads as its letters); the cluster's other glyphs read as nothing. A zero-width
  cluster (a mark set on its own) reads with the cluster on its line whose text it continues. A
  hyphen a break inserted reads as U+00AD (ISO 32000-1 14.8.2.2).
- **Paint:** fill is render mode 0 in the text's colour, a `text-stroke` mode 2 with its width in
  user space, its join and miter limit 4; overprinting fill, stroke or both is `/ov`, `/ovf` or
  `/ovs`. Gradient text clips (mode 7) and its shade fills the clip (`/tgN sh`). A glyph with no
  outline shows in whatever text object is open.
- **Outlines:** a font expresses every glyph but one case: a stroke on gradient text, which mode 2
  would paint under the shade, is the glyph's outline stroked as a path over it (`/Artifact`). A
  hard shade's copy of text is paint ([PUBLISHING](PUBLISHING.md#processing-order)), not text.
- **Maths:** an equation's maths, or unbreakable inline maths, reads as one U+FFFC; breakable
  inline maths a U+FFFC per piece and space. `/Span << /ActualText … >>` holds its notation as
  written, its element a `Formula`; broken, the first line reads the whole notation and
  continuations an empty ActualText.
- **Scope:** lines take their scopes' maps and clips and are shown inside them, in a group's form;
  one under an empty clip or at zero opacity paints nothing and is not shown; a partly clipped one
  keeps its whole text. Furniture repeats per page.

### PDF text order

Readers take text in content order, so the page's stream is ordered for reading where paint allows
(`src/text_svg_pdf_order.c`); order moves no pixel. Reading order is `reading-order:`, else
declaration; omitted stories, then furniture.

- **Within a line:** clusters that read as text left to right, run by run of the marked-content
  sequence they read in, readers applying bidi; each run's other glyphs (a mark, a part of a
  conjunct, a formula's notation) before them, outside the span a formula's text replaces. A line
  keeps its paint order when a glyph would move past one it overlaps in a different paint (stroke,
  colour, gradient or ink).
- **On a page:** a line with its rules, a graphic and a scope (its contents ordered within it, its
  box theirs under its clip and map) are blocks keyed by reading order; a figure's graphic takes
  its line's key, a keyless block the next one's. A block moves before an earlier one only when that
  one reads later and their boxes do not meet. What overlaps keeps paint order. Only pages with
  an inversion need boxes. One pass over the units uses each unit's range of rules, whether or
  not it also has glyphs. Rules and graphics are `/Artifact`.

A line unit names the display line, which supplies its cluster and glyph ranges to ordering and
painting. The writer reserves scratch for the most glyphs on one line and the most units on one
page.

`pdftotext -raw` follows this order. Evidence: `litryn.composition_output` (`pdftotext -raw` and
`-bbox`; `pdftoppm` across reading orders).

### PDF links

`\link` is a URI annotation; `\link` and `\ref` to a label are GoTo actions to a named destination
in `/Dests`: the label's first placed line (a repeated label's first page in reading order). A
page's id goes to the whole page (`/Fit`), a frame's to its top left as `x` and `y` place it (no
group transform), a story's or paginate's to its first placed line. An annotation covers each
visually contiguous run on a line, under a transform with `QuadPoints`; styles change paint only.
Addresses keep printable ASCII; space, controls and other bytes are percent-encoded; only URI and
GoTo actions exist. A target with no placed line leaves plain text; `\contents` entries are not
linked; SVG has no anchors.

### Tagged PDF profile

Every PDF carries a structure tree built from the source, never from paint: a defined profile, not
PDF/UA or another certification; no validator has run.

| Source | Structure |
| --- | --- |
| Document | `Document`; `/Lang`, `/MarkInfo << /Marked true >>`, `/StructTreeRoot` |
| `\document(title:, author:, description:, keywords:)` | Info `/Title`, `/Author`, `/Subject`, `/Keywords`; with a title `/DisplayDocTitle true` |
| Page numbering | `/PageLabels` ranges where style or prefix changes or the count jumps; none for 1, 2, 3 |
| Headings | `H1` to `H6`; each read heading a bookmark (`/Outlines`) titled with its plain text, nested under the nearest earlier lower level, open, `/XYZ` to its first line; none overset, non-printing, under an empty clip or with no text |
| Prose, `\block`, `\contents` entries | `P`, `/Lang` where it differs |
| Text after a block inside its paragraph ([LANGUAGE](LANGUAGE.md#blocks-inside-a-paragraph)) | A sibling `P` whose user property `Continues` is true (`/MarkInfo` adds `/UserProperties true`); ordinary after a block opening its paragraph |
| `\verbatim`; `\quote` | `Code`; `BlockQuote` |
| `\list`, `\item` | `L`, `LI`, marker `Lbl`, blocks `LBody` |
| `\figure` | `Figure` with `/Alt`, Layout `/BBox`, its `Caption` before or after as written |
| `\table`, `\row`, `\cell` | `Table` with `Caption`, `THead`, `TBody`, `TFoot`, rows `TR`; header cells `TH` with `/A << /O /Table /Scope /Column >>`, others `TD`; `/RowSpan`, `/ColSpan`, no element for a covered position; empty cells kept |
| A page-tree `\image` | With nonempty `alt`, one `Figure` per placement with `/Alt` and the transformed picture's Layout `/BBox` before clipping. These follow the stories in page and paint order, including on pages with no text. Otherwise `/Artifact` |
| A picture with `alt: ""` | `/Artifact`; a caption stays text |
| An anchored `\group` or `\image` on its own lines or in a margin | With non-empty `alt`, a `Figure` with `/Alt` and `/BBox` in reading order; else `/Artifact` |
| One in its line (or an artwork use, a Lua visual, a margin note written in it) | With `alt`, a `Figure` among its paragraph's text (inside its `Link`), `/BBox` where it paints (none in a turned cell); else marked content of the `P`, reading as U+FFFC |
| `\link`, `\ref` | `Link` with its marked content and an `OBJR` per annotation |
| A run in another `language:` | `Span` with `/Lang` (inside its `Link`); a note's mark splits it |
| `\footnote` | `Note` where its mark stands: the mark `Lbl`, then its paragraphs; the set number `/Artifact << /Type /Pagination >>` |
| `\endnote`, `\endnotes` | An `LI` of the collecting `L`, number `Lbl`, paragraphs `LBody` |
| `\( … \)`, `\equation` maths | `Formula` with the notation as `/Alt`; an equation's `P` holds it and its number; MathML as associated file (`/AF`, PDF 2.0): `formula-N.mml`, `/AFRelationship /Supplement`, `application/mathml+xml` presentation MathML (`math_mathml.c`), the TeX as its `application/x-tex` annotation |
| Repeated furniture, repeated header and footer rows | `/Artifact << /Type /Pagination >>` |
| Page tree shapes and images, rules, a stroke drawn as an outline | `/Artifact` |
| A `non-printing:` layer | Nothing |

The tree is reading order, then source order; a paragraph across pages is one element. The text is
the marked content, a sequence per run of link state and per maths object, in the page's
stream; a figure in a transparency group is marked in that form (its `/StructParents`, the `MCR`'s
`/Stm`). An element's `/Pg` is the page of its first content in a page's stream, whose content its
`/K` holds as bare MCIDs; content on another page or in a form is an `MCR` naming its own. `/StructParents` per page and form, `/StructParent` per annotation, one `/ParentTree`;
nothing unplaced, clipped empty or transparent is in the tree. The table is the whole profile: no
inline formatting elements, note `/ID` or `Reference`, `/Headers`, `/Summary`, element `/Title` or
other `/ActualText`. A `\figure` with no `alt:` leaves a `Figure` without `/Alt`.

Evidence: `litryn.composition_output` (`examples/tagged-publication.litryn`, every MCID against the
parent tree); `page_image_tags`, `tagged_table_evidence`, `bookmark_evidence`, `note_span_evidence`,
`math_tagging_evidence` (with `litryn.math` `mathml_forms`) and `composed_tagged_failures` in
`litryn.native_scene`.

### PDF/X-4

`litryn compile --pdf-standard x4` and the Export dialog write the same pages as PDF/X-4 (ISO
15930-7:2010), a tool setting ([LANGUAGE §10](LANGUAGE.md#10-language-versus-gui)).
`litryn.pdfx_output` checks each rule below with its own reader and breaks each in a negative
control. No external preflight has run (STATUS) and no press certification is claimed.

- **Version:** `%PDF-1.6`, catalog `/Metadata`. Info: `/GTS_PDFXVersion (PDF/X-4)`,
  `/Trapped /False`, the [document's](#tagged-pdf-profile), `/Creator`, `/Producer (Litryn)`, equal
  `/CreationDate` and `/ModDate` in UTC (`D:YYYYMMDDHHmmSSZ`): `SOURCE_DATE_EPOCH` or now on the
  command line, the clock in the editor. Equal inputs and times write equal bytes.
- **Metadata:** an uncompressed XMP packet saying what Info says; `xmpMM:DocumentID` and
  `xmpMM:InstanceID` a version-5-layout UUID of the SHA-256 of every earlier byte, `xmpMM:VersionID`
  1, `xmpMM:RenditionClass` default; `/ID` the digest's first 16 bytes twice.
- **Output intent:** the [CMYK profile](#print-colour), `/Info` from its `desc` tag (else `Custom`):
  an output profile (class `prtr`). `examples/resources/litryn-cmyk.icc`, generated by
  `tools/icc_profiles.py` from an ideal-ink model, is one; a print shop's replaces it.
- **Colour:** no DeviceRGB: sRGB is `/srgb`, `[/ICCBased n 0 R]` of a built-in v2.1 profile
  (`src/srgb_profile.h`, judged sRGB by `src/icc.c`), for shadings, images and rasters too; an
  image's own profile stays its own; blending is DeviceCMYK. MediaBox, BleedBox and TrimBox nest.
- **Not written:** link annotations (links stay tagged, outlines stay), MathML files,
  `/Interpolate true`. Every font is in the file.

**Refusals.** Export writes nothing and lists every reason, located: no `cmyk-profile:` (3225), or no
title, from `title:` or a `\title` (3227), at `\document`; a profile not an output profile of 2 or 4.0 to 4.4 (3226); a
control character in a metadata field (3228); a page past 14,400 units (200 inches) a side with
bleed and slug (3232, at its `\page` or once at its `\paginate`); an image's profile newer than 4.4
(3233; version 5 is refused on reading in every export; one sRGB by colorimetry is written as the
built-in profile). Each placed PDF page, once by file, page and box at its `\image`: uncharacterised
DeviceRGB in content, resources, forms, patterns or Type 3 glyphs (3229); `/Interpolate true`, a
transfer function or a profile newer than 4.4 (3230); a filter other than Flate, an unlexable stream
or an unreadable profile version (3231). DeviceRGB is characterised (PDF 1.7 8.6.5.6) when every
resource dictionary reached holds a CIE-based `/DefaultRGB` (`[/ICCBased s]` `/N 3`, or
`[/CalRGB …]`) and no group has `/CS /DeviceRGB`. The command exits 7; `--check` checks without
writing; an unknown value or non-PDF output is a usage error (exit 2). The ordinary PDF writes
larger pages as they are, without `/UserUnit`.

**Warnings.** This export reads ISO 15930-7 as citing ICC version 4.2 (ICC.1:2004-10), an
unconfirmed reading, so a 4.3 or 4.4 profile is written with warning 4020 where it is named (the
option; an image's `\image` once a file; a placed page's once a version a page). The command prints
`warning:` lines ending `(ICC version 4.3)` and exits 0; the Export dialog
([EDITOR_APP](EDITOR_APP.md)) lists each with **Show in Source**.


### PDF file structure

A PDF's objects that are not streams (the catalog, pages, fonts' dictionaries and descriptors,
annotations, the structure tree's elements, outlines, Info) are written into object streams (ISO
32000-1 7.5.7), 128 to a stream in the order written, each stream where the last of its objects
would have stood and Flate-compressed as every generated stream is ([PDF output
size](#pdf-output-size)). Streams stay in place, the X-4 metadata among them. The object streams
take the numbers after every object the plan numbers, then one cross-reference stream (7.5.8) after
the last object indexes them all: `/W [1 w 2]` with `w` the fewest bytes holding the largest offset
or object stream number, row 0 the free list's head (0, 0, 65535), an object in place by its offset
at generation 0, a packed one by its object stream and index there. Its rows are compressed through
PNG's Up predictor (`/DecodeParms << /Columns c /Predictor 12 >>`) and its dictionary is the
trailer: `/Size`, `/Root`, `/Info` where there is one, and for X-4 `/ID`. `startxref` names it.
There is no classic cross-reference table and no linearization; an incremental update is never
written. Uncompressed output (`--pdf-uncompressed`) keeps the same structure with the object streams
and rows unfiltered.

A PDF is written in one pass, from windows of pages (`litryn_text_svg_pdf_begin`, `_add`, `_end`): a
page with its links as it comes, an image, pattern or form at its first use, and fonts, the
structure tree and destinations, gathered as pages are read, at the end. The bytes are the same
however the pages are divided, so the editor composes [a few at a
time](PUBLISHING.md#pending-pages). The writer gathers at most one object stream's values at a time,
so the structure adds a bounded buffer to the writer's storage however long the document. The 128 is
measured: over the bundled examples set in Tinos and two long documents
([EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md#pdf-file-size)), 64 a stream writes 0.6% more than 128
and 256 only 0.2% less, while a reader inflates a whole object stream to reach one of its objects.
Equal inputs write equal bytes; X-4's document identifier digests every byte before the metadata,
object streams included.

The tests' readers (`tests/pdf_streams.h`, `tests/pdf_streams.mjs`, `native_proof.py`) put each
object stream's objects back in place before they read, and `pdf_streams_structure` reads the
structure itself by none of the writer's code: every row, each object stream's membership,
generation 0, with negative controls (`litryn.native_scene` `composed_object_streams`, also every
allocation failing in turn). Core's PDF reader (`src/pdf.h`) and Poppler (`pdftotext`, `pdfinfo`)
read the output; no qpdf or veraPDF check has run. `litryn.pdf_writer_fuzz` replays every bundled
example under every write mode and bound (`tests/test_pdf_writer_fuzz.c`), and requires each format
of a scene nobody asks (`LITRYN_PUBLICATION_QUERIES_NONE`) to equal that of the same scene with every
index, byte for byte; in a sanitizer tree whose C and C++ compilers are Clang with libFuzzer the
same harness is the fuzz target `litryn_pdf_writer_fuzzer`, the writer's code instrumented for
coverage.

### PDF output size

Every generated stream goes through core's deflate (`src/deflate.c`, RFC 1951 in RFC 1950's
wrapper): contents, forms, font programs, ToUnicode, MathML, written ICC profiles and decoded
samples, with `/FlateDecode` only where smaller. JPEG, a PNG's own zlib stream and iCCP, and placed
PDF pages pass through; XMP stays uncompressed. The compressor (zlib level 6's parameters, each
block the smallest of dynamic Huffman, fixed or stored) is deterministic however its input is split.
A writer keeps one state, regrown between streams. A compressing state takes at most 349 KB.
A stored stream needs only its block (at most 65,535 bytes) and at most 1 KiB of state and framing.
Only a compressing state owns Huffman tables, chains and tokens. Output is limited on bytes written.

It is the one compressor: the PNG provider writes TIFF previews with it and the effect raster its
indexed PNGs (entry i the paint at alpha i, `litryn_png_filter_row`). PDF decodes neither: an
effect's soft mask is its PNG's zlib stream, read as grey alpha (`litryn_effect_pixels_paint` checks
that from the chunks), its image one pixel of the paint (ISO 32000-1 11.6.5.3); an enclosing effect
decodes an inner one (`litryn_effect_pixels_decode`). libpng is decode-only (`cmake/PNG.cmake`);
only the oracle `litryn_zlib_deflate_oracle` links zlib's deflate.

Numbers take their shortest form for the [nine-decimal](#svg-output) value (`-.25`), never another
value (`litryn_text_svg_pdf_number`; oracle `pdf_decimal_format`). `--pdf-uncompressed`
(`litryn_text_svg_limits.uncompressed`) writes streams as they are and samples as stored blocks.
Tests read through an inflater (`tests/pdf_streams.h`, `tests/pdf_streams.mjs`, `native_proof.py`),
object streams expanded ([PDF file structure](#pdf-file-structure)), and hold default output to
uncompressed object by object (`pdf_streams_same`). Oracles: round trips through core's and zlib's
inflaters, the pinned corpus (`litryn.deflate`, `litryn.deflate_zlib`, `litryn.pdf_inflate`) and
`litryn.deflate_fuzz`.

## SVG

### SVG output

The same painter writes a self-contained standalone SVG page with exact outline and PNG resources,
its viewport reaching the farther of bleed and slug without moving the paper origin. The script-free
reference HTML holds local path definitions and uses, no SVG text, foreignObject, webfont or layout
CSS, under a CSP admitting only its inline stylesheet: 24-pixel padding, white pages, visible
overflow, overfull pages labelled, blank pages kept. Resizing cannot reflow glyphs.

Numbers use a locale-independent nine-decimal approximation of the binary64 value, magnitude at most
1e6 (beyond, or nonfinite, refuses): multiply by 1e9, add 0.5, truncate; no minus on a rounded zero.
Intermediates stay below 2^50, so the error is at most **0.625e-9 of the binary64 input**, excluding
earlier arithmetic. No paint approximation feeds layout, membership or fingerprints.

### Placed SVG drawings

A placed SVG is read by a bounded reader in core (`src/svg.c`) into native paint. The image owner
refuses only a file that does not read or passes bounds; anything else is refused at the image
naming it. The scene paints a scope clipped to the image's window, a scope mapping the viewport onto
its rectangle, then the drawing, every record the image's source; native SVG writes an empty image
there first so the editor finds it. Arithmetic is IEEE double `+ - * /` and an iterated square root
(no library function or fused multiply-add) rounded once to Q31.32, the same on every host.

- **Read:** UTF-8 XML with predefined entities, character references, comments, CDATA and processing
  instructions other than style sheets; prefixed SVG elements drawn, other namespaces ignored. `g`;
  `path` (arcs as cubics of at most 90 degrees ending exactly as written), `rect` with radii,
  `circle`, `ellipse`, `line`, `polyline`, `polygon`; presentation attributes and `style`, a nested
  `svg`'s `style` winning.
- **Paint:** `none`, a colour (`#rgb`, `#rrggbb`, `rgb()`, CSS names, `currentColor`) or `url(#…)`
  with fallback; `opacity` and fill and stroke opacity as scopes; fill rule, width, caps, joins,
  miter limit, dashes (odd lists doubled). Linear gradients in user space or the exact box, through
  `href` and `gradientTransform`; radial ones without focal point, a circle where the map keeps one,
  else an ellipse. Under `\document(cmyk-profile:)` an exact `#000` fill or stroke, not a gradient,
  prints as K100.
- **Structure:** `transform` is a scope's matrix; a nested `svg`, or a `symbol` a `use` draws, is a
  scope clipped to its rectangle (unless `overflow` is visible or auto) mapping its viewBox; a `use`
  draws its target as its child at `x`, `y`; `clip-path` names a one-shape `clipPath` in user space.
  The root's `viewBox` and `preserveAspectRatio` map onto `width` and `height` (absolute; a number
  is a 1/96-inch pixel; one missing follows the aspect, both the viewBox). A geometry percentage is
  of the viewport's width (`x`, `cx`, `x1`, `x2`, `width`, `rx`), height (the `y` ones, `height`,
  `ry`) or sqrt((w² + h²)/2) (`r`, `stroke-width`); other percentages refuse (3116).

Refused: malformed XML, a DTD, another encoding, a duplicate attribute, a root other than SVG's
`svg`, a self-reaching `use`, a transform on a `tspan` or `textPath` (3108); a `script` or event
attribute (3109); an `href` or `url()` outside the file (3110); `image`, `foreignObject` (3111); a
filter or mask (3112); a `style` element, `xml-stylesheet` or CSS beyond presentation declarations
(3113); animation (3114); text the document cannot set (3115); any element, attribute or value the
lists above do not admit, among them `overflow` in a nested `style`, a non-zero dash offset, a zero
dash, stop opacity, gradient strokes and font-relative lengths (3116); no size
(3117); past 16,384 elements (as many again by `use`), 64 levels, 24 scopes, 4,096 items or a
million units (3118); memory is bounded only by allocation.

**Text** is set in declared faces (LANGUAGE §12), filled and stroked as shapes and drawn as glyph
outlines under the drawing's transforms and clips. Its layout is SVG 2's (§11.5 lists by UTF-16 code
unit, chunks anchored whole, `xml:space`; §11.8 `textPath` with `startOffset`, `method` `align` or
`stretch` and `side`; §11.5.2 `textLength` with either `lengthAdjust`), with Litryn's choices:

- A face is the first `font-family` a `\font` declares (CSS name comparison; an unquoted generic
  names none) at `font-weight` (`normal`/400, `bold`/700) and `font-style`; no later family, no
  stand-in; with no `\font`, no SVG text.
- A cluster off an open path is not drawn; on a closed subpath it wraps. `spacing="auto"` keeps the
  advances. Flattening stays within the editor's tolerance on paper.
- `letter-spacing` and `word-spacing` (`normal` or user units) follow each grapheme cluster and
  space before anchoring; spaced letters drop optional ligatures as `tracking` does. A non-first
  character positioned apart splits its cluster; a combining mark's values are not read. A `tref`
  sets the named element's characters as a `tspan`; `opacity="0"` lays out unseen; `display="none"`
  is not text.
- `text-decoration` (CSS Text Decoration 3 and 4; longhands only in `style`) draws across its
  descendants in its own fill and stroke (its colour paints nothing, SVG 2 §11.11), one band of its
  own face at its own size, in Firefox's style forms; upright glyphs on a baseline share a band,
  turned glyphs take their own, stretched ones bend as one ribbon. `text-decoration-skip-ink`
  (`style` only) cuts underlines and overlines round each glyph's outline, `auto` leaving Han,
  Hiragana, Katakana, Bopomofo and Hangul whole. On a `g`, `use` or root `svg` it reaches each
  `text` below, outermost underline first, innermost line-through first.
- An `objectBoundingBox` gradient spans the `text`'s box (the union of shown glyphs'
  advance-by-ascent-and-descent cells), shared by every run.

Refused under text: an undeclared family or face, a missing glyph, right-to-left or mixed-script
runs, a `tspan`, `tref` or `textPath` outside or nested, a path too large to flatten, the `font`
shorthand (3115); percentage or `em` spacing, gradient strokes, decoration longhand attributes, a
decorated `tspan` or `textPath` with opacity below one or its own clip (3116); a `tref` or
`textPath` naming nothing usable, an unknown `side`, `method` or `spacing`, a repeated decoration
line or kind, a negative `textLength` (3108). Unfilled text needs no face, unless a positioned run's
advance is needed.

## HTML and EPUB

Reflowable output is another rendering of the same text, set in lines by the reader's browser or
reading system, never a substitute for page output and never a layout model of its own. It reads the
one reading structure the tagged PDF reads (`app/native_scene_structure.c`): its elements in reading
order, each paragraph's text from the story's logical text, never paint or glyph order. CSS is output
only.

**Elements.** A heading is `h1`–`h6`, a paragraph `p`, consecutive code paragraphs one `pre`/`code`,
a quote `blockquote`, a list `ol` or `ul` (as its items count) whose item labels are written text at
the start of each item, a table `table` with its `caption`, `thead`, `tbody` and `tfoot`, `th scope`
and row and column spans, a figure `figure` with its picture and `figcaption`. Strong, emphasis,
strike, underline, prose scripts and inline code are `strong`, `em`, `s`, `u`, `sup`, `sub` and
`code`; a span in another language carries `lang` and `xml:lang`, as does the document's root. A
link to an address keeps it; a link or reference to a place in the text is a link to that element's
id (the place's name, or the name after `id-` where it does not start with a letter); a link to a
place not written (a page, a frame) is its text alone. A formula is its MathML (the tagged PDF's),
else its notation in `code`; an equation's number follows its formula in a
`span class="litryn-equation-number"`, the tab that sets the two apart on the page not written. A
footnote's mark is a link (`epub:type="noteref"`) to an `aside` (`epub:type="footnote"`) written
after the top-level block holding the mark, which links back; an endnote's mark links to its item
in the `\endnotes` list (`epub:type="endnote"`), which links back. A note with an `id` has it where
its body stands, and a reference to it leads there. A forced line break is a
`br`, but in a listing, whose lines `pre` keeps.

**Generated text** is written as the page output resolved it, so no sentence loses a word: a
reference's label or page, a list item's or note's number, and `\page-number` and `\page-count` in
a story's text read what the PDF reads there. A contents entry is its line without the page number
after its tab, a link to the heading, figure or table it lists: the semantic index entry whose number
and title the line was made from, in the index's order. A figure or table a contents may list
carries an id (its name, else `_e` and a number), as every heading does (its name, else `_h` and
its place among the headings).

**Left out.** Repeated furniture (running heads, page numbers), pictures of the page tree and
everything else that is the page's and not the text's. A figure's picture is its image file where
its one paint record shows a PNG or JPEG (copied), or a TIFF (its PNG preview); any other picture (a
drawing, a placed SVG or PDF page, several records) is written as its alternative text, counted in
the output's report.

**Pictures.** Each image file is written once, at `images/<sha256>.<png|jpg>`, referred to by that
relative path. Its alternative text is `alt`; a figure with none and no caption has `alt=""`
(decoration); a captioned one omits `alt`, its caption saying what it shows.

**Styles.** One style sheet, `style.css`: a small base, then one class per named paragraph style
(`class` is the style's name) and one rule per element kind, each from the resolved values of the
first paragraph read with it: font family (with a generic family), size, weight, style, colour,
decoration, space before and after, leading, indents, alignment and hyphenation.

**Faces.** Each face the reading text is drawn in, of a family a style names, is embedded when its
own bytes allow it: its name table names the SIL Open Font License (record 13 or 14) and its OS/2
`fsType` permits embedding and subsetting; a face the user adds qualifies the same way, by its own
bytes. It is cut to the characters it sets (HarfBuzz's subsetter, hinting dropped; a variable face
pinned to the instance used), then renamed: the OFL calls a subset a Modified Version, which may not
carry a Reserved Font Name (the bundled Plex, Libertinus, Source Sans 3 and STIX Two Math declare
one), so every embedded face, reserved name or not, takes the family `Litryn Face N` (N per family a
style names) in its name table (records 1–4, 6, 16–18, 21, 22, 25 replaced) and in `style.css`,
which lists it first, before the family's own name and the generic family. The copyright, trademark,
designer and licence records are kept. Each is written once at `fonts/<sha256>.<ttf|otf>` with one
`@font-face` rule (weight, style). A face whose licence or permissions do not allow it (the bundled
Latin Modern Math, under the GUST Font License), drawn only in furniture, or that the subsetter
refuses, is not embedded: the reader's faces set that text. Faces count against the storage budget.

**HTML.** `litryn compile --format html` writes a directory (`NAME-html` beside the input unless
`-o` names one) holding `index.html` (polyglot XHTML5, UTF-8), `style.css`, `images/` and `fonts/`,
each file staged beside its final name and renamed, the document last, so a failed export leaves the
previous document readable.

**EPUB.** `litryn compile --format epub` writes one EPUB 3 file: `mimetype` first and stored, then
`META-INF/container.xml`, `OEBPS/content.opf` (title, author, description, language, a `urn:uuid`
identifier made from the content document's SHA-256, `dcterms:modified` from `SOURCE_DATE_EPOCH`
or the present), `OEBPS/nav.xhtml` (the headings' outline, or the title alone) and the HTML's files
under `OEBPS/`, one content document in the spine. The archive is stored, never compressed, with
fixed dates, so its bytes are exactly the content's; ZIP64 records appear only when a size needs
them.

**Editor.** File → Export… **Download EPUB** writes the EPUB, dated by the editor's clock, and
**Download HTML (.zip)** the HTML's files as one stored ZIP archive, `index.html` first, both from
the current complete publication as a PDF proof is (the same trust and revision checks), titled by
the document's name where it has no title of its own. The dialog says how many figures are written
as their alternative text.

**Failure.** Output is made whole in memory within the export's storage budget
(`LITRYN_ERROR_LIMIT` past it) before anything is written; a failure leaves no partial output. A
scene the PDF preflight refuses is refused alike.

## Evaluated preview

`evaluated_view.h` projects a completed native realization, independent of any renderer, holding the
itemization's chunks, their calls with them, and typography contexts (`litryn_typography_store`) by
reference count;
`document_preview.h` adapts a successful document result and never evaluates. Nested invocations
keep separate identities. Realization and runtime may then die; the caller's allocator and the
chunks' (never the realization's bounded one) outlive the view, held records charged as copies. Each
view has a nonzero, nonreused publication token. Copied authored handles stay in the native view.
The inspector shows a Content input's ordinal and its caller's identity and version. The field's
supplier gives the source range. These records grant no edit authority.

Projection bounds bytes, records, visits, depth and storage (old and new overlapping); failures
preserve previous snapshots and outputs; policies are explicit in `app/preview_policy.c`. A failed
render cannot roll back a committed transaction; there is no logical-HTML or browser-shaped
fallback. `app/evaluated_html.c` serializes the snapshot with native SVG and its packet, full HTML
and sections through one serializer, full output an independent reconstruction control; fixed
scripts build text with DOM Text operations, and only matching native assets supply the engine. This
HTML is the editor's publication form; final output is `litryn compile` (PDF, SVG, facts).
