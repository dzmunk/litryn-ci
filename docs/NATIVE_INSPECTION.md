# Native component inspection

The editor's native publication combines native layout and monochrome outline
painting with detached component semantics. Component hits are **read-only rectangular
inspection**, not insertion positions, exact contour tests, text selection or edit
permission. The source pane is a separate consumer.

## Ownership and preparation

`cli/native_presentation` projects semantics and lays out the **same completed document
result** inside one operation. It does not accept independently assembled paint and
call tables. `text_display` copies page-local line block intervals while pagination
is alive. The native presentation owns a render frame (display and retained immutable
font bundle, evaluated companion), inspection snapshot, one exact source copy and
complete HTML. All source/frontend/evaluator/layout owners can die afterward. The
font provider can die too: the frame retains the byte-backed bundle. The allocator
must outlive all these owners. No query borrows a Lua state or source-piece pointer.

Frame construction checks both paint and semantic producers against the same still-live
materialized input. Equal text or caller-selected publication IDs are insufficient.
Source excerpt acquisition additionally requires the original evaluation source to
remain alive and checks its exact object/revision/length association. These transient
construction checks are not durable identities and are never serialized or consulted
by detached queries; source and itemization owners may die after frame construction.

The generic display/frame interfaces still rely on their provider's font-identity
attestation; a numeric face ID does not prove font contents. The interactive producer
binds the actual immutable resource bundle used for shaping, metrics and outlines.
Source/evaluation/publication/resource identities are compared during packet loading
and against the SVG and semantic manifest. The live association also includes the
fixed native measure and page capacity. These checks establish producer association,
not authentication of arbitrary third-party packets.

`font_outline` opens the retained instances in design units and obtains a conservative
control-point hull through the pinned HarfBuzz draw callbacks. Endpoints and Bezier
controls bound the curve; floor/ceiling first expand the design-unit hull to integer
coordinates, then checked integer rational transforms round outward to Q31.32 inches.
Only outline x receives horizontal expansion. Positioned origins, spacing and tracking
are not scaled again; outline y is inverted once. Empty outlines require the same
provider proof as SVG painting. A failure or exhausted callback/provider allowance
refuses the complete candidate. Provider-owned allocations remain outside project
allocator accounting and this is not a hostile-font memory guarantee.

## Blank-paper pointer routing

The editor uses the bridge's `litryn_edit_pointer` query. The exact
`litryn_edit_point` query remains available for inspection and independent C parity
oracles. Matching assets require the pointer export in addition to ABI14.
Only when the ordinary point query finds no region, the pointer query
uses a bounded native region scan to propose a point inside the nearest rectangle.
Containing column bounds take precedence, followed by vertical and horizontal
distance. The scan includes generated/read-only regions; equal-distance different
editing owners refuse. Signed extremes use unsigned distances and all output is
atomic on limit/argument failure. The bridge then reruns the complete inspection
union and existing caret query at that point. Neither column bounds nor proximity
create authority. Exact hits, overlap refusals, source Reveal and mutation validation
retain their existing contracts. No source bytes or browser text measurements
participate in this routing.

## Regions, indexes and queries

`native_inspection` is portable C17 with no renderer, font, VM or source dependency.
It owns dense component, region and contributor arrays. Regions are tagged:

- A typographic cell uses an unsuppressed nonempty cluster's final horizontal interval
  and its page-local line block interval. Signed/backtracking endpoints are normalized
  only for containment.
- A turned line (on a path, LANGUAGE "Text on a path"; in a turned table cell) has outline regions
  only, each with the contributors and edit target an upright cell's would have: per cluster its
  unturned cell turned as its glyphs are (`litryn_glyph_turn`: every point of the cluster stands
  at `place + axes(x - anchor x, y - anchor y)`, `turn_map.h`, its axes a rotation or, on a path's
  skew, ribbon or stair, another frame) and bounded a unit outward past its
  four corners, then its glyphs' hulls turned with them. A cluster with no glyph has no turn and no
  region; a line with none (an empty line on a path) holds a read-only blank, so every line keeps
  a region. Its editing cells are described under [turned cells](#turned-cells). The installation
  diagnostic gives a draw's matrix too.
- An outline region uses a glyph's transformed conservative hull. It can extend beyond
  the advance cell, including a zero-advance mark or italic overhang.

Nondegenerate rectangles use `[left,right) × [top,bottom)`. Degenerate regions, suppressed
clusters and empty lines/components gain no minimum-width target. A space can have a
cell and no outline. Cell whitespace and holes inside hulls are inspectable; these
rectangles do not claim exact ink coverage. Overflow is not clipped to nominal pages.
The host extends each page's viewport using its own indexed region bounds so separately
presented pages cannot silently overlap.

Capture joins cluster logical intervals to ordered item/mapping intervals using binary
search, retaining nearest component contributors and ordinary contributions. Original
mixed-origin ligatures and combining clusters retain their joint coverage. Composition
replacement/insertion material is explicitly layout-generated and ordinary when no
component producer association exists; it does not borrow a neighboring call.

A balanced immutable bounding tree preserves producer order and prunes page/rectangle
ranges. It does not assume monotone glyph x positions. Pathological overlap can visit
all intersecting leaves, bounded by the query allowance. Coverage uses a sorted compact
(component,region) index and component preorder subtree intervals; iterative heapsort
has no hidden allocation. Query sets use caller scratch, deterministic ascending IDs
and bounded comparisons/shifts. Point and coverage queries allocate nothing.

Only the inspection module hit-tests, from the packet. The editor worker's indexes are created
with `without_hits` in the inspection limits (from `litryn_live_native_policy.queries_elsewhere`):
the descriptors are validated as always, the bounding tree and the coverage index are not built
(the module answers selection too), coverage refuses, hit and frame hits refuse
with an invalid argument, and nearest points and page bounds answer the same. At 440
pages the tree was 35 ms per edit and about 300 MB of the worker's peak, for the story's index
and the scene's. The index keeps its regions and contributors in page chunks (LIVE_PUBLISHING,
native records by page): each page's records relative to that page, a region in 56 bytes (line,
cluster, contributor range and edit target in 32 bits, relative to the page's bases) and a
contributor in 4, with the bases in the page's segment (`litryn_inspection_segment`). Records are
read by value with every number made global (`litryn_native_inspection_region`,
`litryn_native_inspection_contributor`, or `litryn_inspection_reader` in constant time while
reading in order); `litryn_native_inspection_get` returns a view without record arrays. The
capture builds one page at a time and makes each page a chunk when the next begins; the index is
assembled from the segments (`litryn_native_inspection_assemble`, validated as create validates
and holding its own reference on each chunk). A page whose display and semantic signatures match
the story's last capture references that capture's chunk, only its segment's bases moved, when the
capture has an allocator that outlives both (`litryn_live_native_policy.records_allocator`, the
publication's story store); without one it builds the page's records again. Verify captures cold,
sharing nothing, and compares every record through both indexes. The widths are representation
widths: capture, the scene, the packet reader and the chunks refuse past them. At 550 pages the
worker's peak is 2.64 GB and its idle 1.17 GB.

Hits union **all** matching regions. One outer component with no ordinary contribution
selects that occurrence. Ordinary-only/no-hit clears selection. Multiple outer components
or component-plus-ordinary clears unique selection and exposes candidates. Nested
contributors sharing an outer component select that outer occurrence by default.
Navigator selection explicitly descends; repeated placements remain distinct. Coverage
returns disconnected region IDs across lines/pages, labels shared coverage and returns
zero regions for empty output. Failures preserve output arrays/counts; scratch may change.

The identity includes frame, resource namespace, evaluation, source ID/revision/length.
It must match every query. Coordinate conversion accepts finite screen-derived inches,
scales by exactly 2^32 and rounds to nearest integer, ties away from zero, with explicit
signed-range refusal. This approximate input conversion is distinct from exact stored
native coordinates and the SVG decimal paint approximation.

## Read-only Wasm and transport

`wasm/inspection` compiles the same query and packet sources into an isolated module.
It has no source-editing/runtime/shaping/font-loader exports, filesystem or dynamic execution.
ABI14 holds up to four live generations per module instance. Each successful load makes the
next generation number (`litryn_inspection_generation`), and numbers never repeat. Every query
export takes the generation as its first argument and refuses unless it names a live one, so
a retired generation, a refused load or a number never issued answers nothing.
`litryn_inspection_retire(generation)` retires one generation and leaves the others answering. A
retired publication packet's records stay as the base the next changed-page load reads, answering
no query: one such base at a time (a later retirement frees the earlier one), freed when a
changed-page load from it succeeds, and the first entry to give way when every other is in use.
A flat packet's generation is freed at once.
The editor keeps one instance per session, and each publication's frame holds a handle bound to
its own generation; a module that traps is discarded, and the next publication gets a fresh one.
JS reacquires memory views after allocation; u64 exports use unsigned BigInt interpretation.

Private packet version 15 (the flat form) is little-endian, never a C struct dump:

| Offset | Fields |
| --- | --- |
| 0 | Eight-byte magic `LNI`, byte 15, `LE`, two zero bytes |
| 8 | u64 total byte length |
| 16..56 | Six u64 identity fields in the order above |
| 64..104 | u64 page/line/cluster/component/region/contributor counts |
| 112 | u64 edit-target count |
| 120 | u64 editable cell count |
| 128 | u64 framed flag, exactly 0 or 1 |
| 136 onward | Pages (64 bytes each), framed line-column boxes (48 bytes each, one per line only when framed), components (16 bytes), regions (104 bytes), contributor IDs (8 bytes), edit cells (96 bytes), then a bend (64 bytes: four i64 axes, i64 place x, y and anchor x, y) for each turned cell, in cell order, a turned cell's flags holding bit 10 |

### Publication packet: line units (version 17)

Publications travel as packet version 17, which carries the same records grouped by page and
line: a page whose records moved alike keeps its head unit, and a line keeps its own unit
wherever it stands (an edit that moves later pages moves their lines, not their bytes). It is
little-endian and is imported only by rebinding it into the flat form above (whose version is
15), byte for byte, before the ordinary complete decoder; the flat form is what every query
owner and validator sees, and `_litryn_inspection_load` accepts either. Flattening is itself
bounded: the equivalent flat length is computed with checked arithmetic and refused above the
same cap before allocation, and its temporary buffer is released before decoding returns.

| Offset | Fields |
| --- | --- |
| 0 | Eight-byte magic `LNI`, byte 17, `LE`, two zero bytes |
| 8..128 | The version 15 header fields, then u64 flat length (136), run count (144) and turned-cell count (152) |
| 160 | Per page: u64 head-unit bytes, line-unit bytes and run count; then per run u64 reading-order, cluster, target, navigation-group, component and logical bases |
| then | Components, 16 bytes each, as in version 15 |
| then | Per page its head unit: 64-byte box; u32 line and run counts; u32 line count per run; per line its line box when framed (four i64 bounds, u32 reading order relative to its run's, u32 frame), its extent (four i64), u32 bases relative to its run's (cluster, target, group, component, logical) and u32 region, contributor, cell and bend counts |
| then | After each head, a unit per line of the page: its regions (52 bytes), u32 contributors, cells (56), then its turned cells' bends (64: the axes, then place and anchor less the extent's left and top) |

A run is a maximal range of a page's lines with consecutive reading order, in effect one story's
stretch, so the stories of a page shift independently; unframed publications have one run per
page. A line's bases are the smallest values among its records (a run's, the smallest among its
lines'); a line with no record of a kind holds its run's. A line's extent is the smallest left and
top and largest right and bottom of its regions and cells, its line box (or zeros) without any.
A region keeps its left and top less the extent's and the extent's right and bottom less its own
(modulo 2^64), then u32 cluster relative to the line's (`0xffffffff` for none), first contributor
relative to the line's first, contributor count, target relative to the line's (zero unless
TARGET) and kind | flags<<8 | state<<16. A contributor is a u32 component relative to the line's.
A cell is u32 target, cluster, logical start (each relative to the line's), length, group
(relative) and flags, then its four bounds as a region's. A line's unit therefore holds nothing
that depends on where the line stands; page, line, cumulative contributor positions and the
absolute bases come from the table, the head and the page order. A relative field that does not
fit 32 bits refuses at encoding.

The transport units of the packet are the bindings (header and table), the components, then per
page its head unit and its line units in order. The worker leaves out of its bytes the units of a
page whose records it proved copied from the page it last published, giving their lengths; their
bindings are recomputed (from the page's segments when it has one run, else from its records).

The independent witnesses are `litryn_native_inspection_flatten` against
`litryn_native_inspection_encode` on a multi-story publication
(`tests/native_scene_checks.h`, with allocation failure, truncation, mutation and a kept page)
and `flatPacket` in `tests/native_packet_oracle.mjs`, which rebinds the same records in
JavaScript from this table alone; browser tests inspect its flat result.

### Next: moved lines by reference (design, 12 November; being built)

The maintainer chose, on 12 November, the format above so that a line that moves keeps its bytes.
Before it, a page's packet unit was relative to its page, so an edit that moved later pages rewrote
every moved page's unit (about 333 KB at 550 pages of prose), and the host and browser hashed,
transferred and decoded all of it: a reflow from the middle of 550 pages rewrote about 110 MB, and
at 50 pages a page-moving keystroke spent about 50 ms of the browser's 125 on hashing and transfer.
Measured before building (a throwaway probe over the probe documents' reflow, structural and style
edits): every index of a line's records is invariant once relative to the line's smallest values;
bounds are once relative to the line's own record extent (hit areas reach into the gaps around a
line, which change at page edges and around paragraph spacing). In uniform prose 100% of a changed
line's bytes recur unchanged, in the other documents 64-94% (the rest are lines whose own content
changed). Built: the format, the reader's changed loads by line (incremental reader below) and
the worker's moved lines by proof. Each capture records which lines it took whole from its story's
last capture (both a line's regions and its cells, each moved alike: `litryn_inspection_reuse.passed`);
the presentation keeps, per line, the line it took them from (`record_lines`). The publication maps
each line through its story to the line of the publication its units were retained from (a story
not captured again keeps its own lines) and refers to that line's unit: the packet leaves its bytes
out (the head entry is still measured from its records), the sections refer to it, and the host and
browser neither receive nor hash it. A reflow from the middle of 550 pages sends about 1.1 MB of
packet instead of 92 MB; the multi-story continuation example about 6% of its packet. Verify encodes
every line and refuses a publication in which a line so taken differs from its encoding (a line
mapped to its neighbour refuses, the negative control). Next, in order:

- Page paint has the same split inside its page unit (TEXT_DISPLAY, Glyph runs): glyph records
  relative to their line under a line table on the run element. The worker copies a moved line's
  records and its part of the page key from where the line last stood, and the editor parses each
  line once by its text (paint stage of a reflow at 550 pages 168 to about 80 ms). Paint lines as
  wire units of their own, which would also spare the host and browser hashing and transfer of a
  moved page's paint (about 18 MB on a reflow from the middle of 550 pages, under 2 MB at 50), are
  decided by the measured cost of each unit on a keystroke.
- Typing at 550 pages and the caret at 50 pages must not get worse for the units added (a unit per
  line; the empty separators before snapshot units, about 18 a page, are no longer listed).

### Flat records

Each page has eight little-endian u64 slots: paper width/height (0/8), body
left/top/right/bottom (16/24/32/40), consumed flow extent (48), and flags (56).
Flags are SOURCE_PAGE=1, blank=2, overfull=4; all remaining bits refuse. Lengths
must fit the nonnegative signed native domain. Body rectangles must be positive
and inside fixed paper. Legacy bodies equal the complete panel and consumed height;
source-page overfull agrees with consumed extent exceeding body height. Text ink may
overhang. In uniform prose, blank cells span the page body and leading GAP free
space cannot enter its left margin. In framed publications they use the actual
column instead. `_litryn_inspection_page_box_field(page,field)` exposes these geometry
facts read-only. Every owned copy and decoder staging allocation counts toward the
existing storage quota; the wire includes 64 bytes per emitted page.

When framed, each paint-line record carries signed left/top/right/bottom column
bounds followed by u64 page and reading ordinal. Bounds have positive area;
page association is exact, records are page-major, and reading ordinals form a
complete permutation. Variable page sizes are admitted only through this explicit
mode. Text/blank/GAP vertical cells stay within their column; outline ink may
overhang. Blank and GAP horizontal admission uses that column, not page margins.
No column record is source evidence or an editable target.

Detached capture owns these records. Native navigation sorts lines by their
reading ordinal while retaining visual edge order within a line; output cell,
cluster, line and page IDs remain paint-local. Logical selection uses original
source/logical ranges. Both constructors and import validate the bounds/order;
allocation, staging overlap, permutation and construction visits consume existing
limits. Old reader assets refuse the new packet; editor build/launch requires the
matching packet12 manifest. Uniform-prose page and gap checks remain in place.

A SOURCE_BREAK edit record (kind 3) covers one authored hard-break interval
that have no paint cluster. It is suppressed, has cluster `UINT64_MAX`, nonzero
logical length and zero horizontal extent, and has no word edges, RTL or singleton
flags. It must immediately precede a real unsuppressed Text or empty-hard-line cell with the same
target, navigation group, page, line and vertical bounds; its logical end and x
match that cell's start and left edge. Normal target nonoverlap validation applies.
It contributes range coverage but never a hit, caret, navigation stop or highlight.
Capture admits only same-target authored HardBreak mappings before a placed cell;
it creates no geometry for overset or generated output. Records, source slots,
allocation overlap and lookup work use the existing limits. The reader requires
packet 12; the exported operations and the application wire are unchanged.
Packets containing edit cells require an edit-reader output, even for read-only
inspection callers; omitting that output refuses before allocation.

A HARDLINE cell (kind 4) is the singleton at the start of an actual composed
empty line inside Text. Its zero-length logical position is distinct from a
persistent blank Paragraph. The native line retains the exact composition interval;
its adjoining authored break supplies current source mapping and target proof.
Generated or repeated output has no editable singleton. The cell's right edge is the real
page body or frame column's, its left edge is the origin native layout gave the line
(a blank cell likewise, so an empty centered paragraph's caret is centered), it has no
cluster/word edges/RTL/suppression, and only its even stop exists, at that origin. The
line's whole box takes clicks, and the blank region remains that box. These cells consume existing blank/singleton,
record, visit and storage allowances. Each preceding break has separate noninteractive
coverage; a range cannot skip an empty line's logical boundary.

Cell flags retain RTL/suppressed bits 0/1, low kind bits 2/3, singleton-right bit 4,
and before/after word flags at bits 5–8. Bit 9 carries the high kind bit; only
kinds 0–4 are admitted. The independent wire witness requires kind4 flags `0x200`,
matching native BLANK inspection bounds/target, and refusal of packet11 or malformed
associations without altering either output owner. Bridge ABI14 is unchanged.

A component stores parent (`UINT64_MAX` for root) and exclusive preorder end. A region
stores four signed two's-complement coordinates, page/line/cluster, contributor first/count,
kind and flags (ordinary bit 0, layout-generated bit 1, direct-story bit 2), followed by u64 edit state
and target index (zero except for TARGET). Decoder checks exact lengths,
size products and wasm32 narrowing before allocation; constructor checks IDs, preorder,
line/page/cluster consistency, contributor order/partition and rectangle validity.
Unknown versions/kinds/flags refuse. Source/input Strings stay in the existing inert
semantic payload; no source bytes are interpreted by the query module.

Limits are positive and independent: record count, retained/copy-overlap storage,
ancestry depth, query visits, candidates and coverage output. Outline preparation has
unique-glyph, segment, provider-work and storage caps. Native host limits currently
admit 8,000,000 query records/visits, depth 1,000, 1,000 candidates, 200,000 coverage
regions, 512 MiB query construction storage and a 96 MiB packet, enough for a report past a
hundred pages. Wasm memory is capped
at 1 GiB; its fixed scratch/output arrays hold 200,000 indexes each. The base64 packet and SVG/semantic HTML share the outgoing
artifact allowance (`paint` in `protocol/editor_app.json`). The page checks canonical base64 and
the decoded size against the declared one before allocating the packet. Native `atob` adds a
temporary binary string; it does not bypass that check. The parsed transport string is released after import;
the complete snapshot stays independently inspectable: an editor-staged page's `#snapshot` node
names the publication (version, publication, revision, evaluation, source identity and length,
`complete: false`) and `litrynPreview.snapshot()` returns a copy of the snapshot as staged; a cold
artifact page's node holds it whole. Reader retirement releases its
native owner and JavaScript engine reference, including discarded candidates. Browser
GC and process allocator retention are measured separately from reachable ownership.
Wrapping adds no packet semantics or source
authority; it validates decoded size and all blocks before allocating. See
[EDITOR_PROSE](EDITOR_PROSE.md).
The worker's caller quota has no fixed limit on either route (ROADMAP D11): it counts, as the
indicator, fonts, session, last-good/candidate,
evaluation, simultaneous layout intermediates and serialized output. Browser, Node
and provider allocations have separate finite retention policies, not C heap claims.
Construction work reports record/index visits; heapsort comparisons are bounded by
record count but are not advertised as individually charged query visits.

## Browser and live lifecycle

The actual SVG `getScreenCTM()` converts iframe client coordinates to page user space.
Finite invertible 2D transforms are required. JS passes the resulting inches to C;
DOM nodes identify only the page, never component ownership. There is no DOM caret,
hidden shaped-text layer, nearest-path lookup or per-character division. Highlights
are noninteractive SVG overlays and cannot alter painting/layout. An explicit logical
transcript and exact byte-oriented source inspector remain read-only; the outline
surface does not implement ordinary text selection or a full accessibility tree.

The editor's owned presentation shell may retain an exact native SVG page while
replacing its reader. A candidate first imports a complete packet as a new generation of the
session's reader and validates all page associations. A private adoption plan binds
its new page index and new overlays to retained paint only after exact producer
payload/resource comparison. Page attributes come from the current native owner;
old handlers abort before new handlers attach. The shell supplies no stop, source
endpoint or query answer. Retiring a generation is terminal for its queries; the displayed
generation keeps answering until an edit commits or the candidate's adoption retires it, and its
records then serve only as the next load's base. Cold/reference rendering uses the same geometry adapter without this
presentation adoption. See [EDITOR_PROSE](EDITOR_PROSE.md) for the bounded lifetime.

The existing live shell stages one candidate, waits for Wasm/packet/view initialization,
and obtains final fresh status before adoption. Three consecutive initialization
failures stop automatic retries for that association until a new publication or
explicit reload; invalid packets never become partly usable frames. Routine request issuance is not a
source observation. Retirement clears native handles, highlights and every inspection
entry point, including initialization still in flight. A stale frame stays visible
as historical paint but cannot inspect current source. Fonts and layout policy are
fixed for the session; restart explicitly to change them. GETs, clicks, navigator,
repaint and resize perform no evaluation, shaping, outline extraction or file writes.

### Incremental reader (design, 8 November; being built)

A fresh reader per publication costs as much as the worker's whole keystroke. At 25, 50, 100
and 440 pages, `_litryn_inspection_load` takes 41, 97, 200 and 1226 ms; the packet's flat form
is 8, 17, 33 and 183 MB. On the 14-page report this staging is 53 of a visual keystroke's 121 ms.
Natively at 100 pages, flattening takes 59 ms and decoding 185 ms. Of the decoding, the indexes
only user actions read take 65 ms: the inspection tree and coverage, and the edit point tree,
movement and word indexes. The maintainer chose to replace the fresh reader with one reader per
session that each publication updates. The design keeps what the fresh reader protects: no
selection, stop or query answer of an earlier publication acts on a later one.

- **Generations, not tombstones.** One module instance serves the editor for the session.
  Each load makes a new generation, and every query export takes the generation its caller was
  given. A query naming any other generation refuses before reading. A retired generation is
  never current again, so old closures and stale stop IDs refuse as they do today against a
  tombstoned instance. A load builds the new generation completely before it becomes current. A
  failed load changes nothing: the displayed publication's generation keeps answering, and only
  the candidate falls back to a fresh instance and a complete import, as now.
- **Lines, not packets.** The reader keeps each page's inspection and edit chunks and each line's
  head (packet version 16). A load names, for each line, either the previous generation's line
  whose unit is byte-identical, or new bytes; every page's head unit is loaded. A page all of whose
  lines are one previous page's in order, with the same geometry and every binding moved alike,
  takes that page's chunks by reference with new bases, as the worker assembles from its last
  inspection (`litryn_native_inspection_assemble`, `litryn_native_edit_assemble_pages`). Any other
  page is made whole: its new lines decoded, its taken lines' records moved from the previous
  generation to the new head's extent and bases (their units being equal, so are their relative
  fields). Stop IDs stay 2 × the global cell index; the bases make them global. JavaScript copies
  only the head units and new lines into the module's memory.
- **Indexes when asked.** The indexes no install reads are built on the first query that needs
  them: the region tree, coverage and outermost components, and the edit point tree, movement and
  word indexes. Every install still reads the identities, counts, page and component fields, the
  relocation stop, its range and a short adjacency walk. Those need only the cells, their target
  order and the range order. Admission does not move: every check those builders make (box
  validity, contributor order, cell seams, target contiguity) still runs at load, so an invalid
  packet never becomes a partly usable reader. Only the index data waits. A build that fails on
  allocation refuses its query; the generation still answers every other query.
- **Page-scoped where the query is.** The region tree and the edit point tree answer one page at a
  time, so each is built per page and kept with that page's chunk. A page taken by reference keeps
  its trees, and the first click after a keystroke builds only the new pages' trees. Coverage,
  outermost components, the target and range orders, movement and the group indexes span pages
  and stay global per generation; measurement decides which of them later become proportional.
- **Oracles.** A cold load and a reader whose previous generation failed import complete
  packets. Under verify, opted into by `#reader-verify=1` on a fresh launch URL (as
  `#serialization-profile=1` is), every incremental load is followed by a complete import into a
  separate instance. Every field the reader exports for every page, cell and stop, and every
  range, movement and point answer of a fixed probe set, must be equal; any difference refuses
  the publication. The reader tests (`tests/native_inspection_wasm.mjs`,
  `tests/native_edit_wasm.mjs`, `tests/native_packet_replay_wasm.mjs`) cover the first query
  after a load and allocation failure in a lazy build.
- **Contracts.** Generations replaced the terminal-retirement and fresh-instance rules here and
  in PUBLICATION_UPDATES, EDITOR_APP, FORWARD_EDITING, ARCHITECTURE and EDITOR_PROSE; page loads
  replaced PUBLICATION_UPDATES's complete import.

Order: the indexes when asked, first in the fresh reader; then generations in the module's ABI
(ABI14); then page loads; then whatever per-load work measurement still shows growing with the
document, such as the target order, range order and components.

Built so far: generations (ABI14; [read-only Wasm](#read-only-wasm-and-transport)), page
loads, and the indexes when asked.

A frame loads a publication by its changed pages (`litryn_inspection_load_changed`,
`litryn_native_inspection_decode_changed`) when the module holds the last generation it loaded,
live or retired. The editor retires the shown publication as soon as an edit commits, so the
retired base is the ordinary case. The frame's packet units are the packet's own (bindings,
components, a unit per page): an empty components unit stays among them, and the frame takes the
changed-page route only when the page units match the bindings' page table.
The frame keeps that generation, each page's packed-unit digest and the page table. A page whose
digest the base had, with the same size and runs and every run's bindings moved alike, is that
base page. Its bytes are left out, and its chunks are taken with bases moved by the new
bindings. Every other page is flattened, read and checked alone, with its region↔cell
association, as the flat decoder does. Both indexes are then assembled from the chunks. A page
whose stories moved apart counts as changed; any refusal loads the complete packet instead.

Each generation keeps its header, table and per-page counts for the next load. Oracles:
- `changed_page_checks` (`tests/native_scene_checks.h`): every subset of reused pages and its
  chain encodes byte for byte as the complete packet; refusals and every allocation failure leave
  the outputs.
- `tests/editor_publication_reuse.mjs`: every publication of its scenarios, framed multi-story
  and image pages included, holds the complete packet's records (`litryn_inspection_same`).
- `#reader-verify=1`: the editor compares each changed-page load with a complete import.

Until 9 November the editor never took this route: its section decoder dropped the empty
components unit of a publication without components, shifting every page key, and the shown
publication's retirement freed the base. The Node tests kept empty units and loaded from a live
base, so they passed; `tests/editor_sections.mjs` now keeps an empty packet unit and
`tests/editor_publication_reuse.mjs` retires the base before each changed-page load. Once the
editor took the route, a third defect showed: an editing index assembled from page chunks kept a
one-leaf point tree and no word edges, so prepared it answered no pointer or word move, while its
records encoded equal (the only comparison the tests made). The assembled index's test now compares
every point, move and word move with the full index, and the reuse test compares each changed-page
load's pointer and frame-pointer answers with the complete load's.

Natively at 100 pages, decoding only: a typing edit's load is
2.5 ms where the complete one is 134 ms, with 99 of 100 pages reused. An edit adding a line is
42–47 ms against 155, the pages after it changed. At 25 pages: 1.9 against 39 ms, and 12.8
against 37.5. The reader decodes deferred
(`litryn_inspection_limits.deferred`). `litryn_native_inspection_prepare` builds the region tree
and coverage on the first hit or selection, and `litryn_native_edit_prepare` builds the point tree
and the movement and word indexes on the first click or arrow key. Both build from the page
chunks exactly what construction would have built: native tests compare every move, word move,
point, hit and coverage answer with an eagerly built index, and fail each allocation. Their trees
are still whole-document, built per generation, until page loads make them per page.

Alternating the two modules, the load went from 109–121 to 77–82 ms at 50 pages and from 192–194
to 134–139 ms at 100.

Use the commands in [EDITOR_QUICKSTART](EDITOR_QUICKSTART.md). Automatic
decorations other than Strike, color/variable fonts, general carets, live font-policy
changes and commercial-print export remain outside this profile. Browser rasterization
is not a pixel-identity guarantee.

## Separate forwarding targets

Bridge ABI14 returns edit state/target independently of component candidates. Region
permission comes from the checked `forward_targets` capture; the point query unions
all matching suppliers. Only identical eligible target IDs across every matching
region yield TARGET. Generated/ordinary, unmarked authored, repeated and mixed states
grant no mutation. The module remains read-only and never plans source changes. The
explicit [in-memory editing host](FORWARD_EDITING.md) uses these IDs as requests to a
separately authorized native revalidation/planning operation. Inspection
stays read-only; navigator selection is not an edit grant.

## Explicit editable geometry

Packet version 12 and bridge ABI14 include the separate read-only `native_edit` owner.
Each 96-byte editable cell stores six u64 indexes (target/page/line/cluster/logical
start/length), four signed i64 bounds, u64 flags (RTL bit 0, suppressed bit 1),
and an opaque u64 navigation group at byte 88. All cells for a target must use
one non-sentinel group. This group supplies detached movement/range evidence; source mutation independently
revalidates both target owners and their unique forward.
Two dense edge slots per cell define the shared public/private namespace; suppressed
slots refuse. A suppressed cell's cluster has no region, or only layout-generated ones (a taken
soft hyphen's hyphen), never an edit target's. Decoding checks target/topology/geometry associations with inspection,
nonoverlapping per-target logical intervals and all products before publishing both
owners. Unknown versions refuse; there is no legacy decoder. Exact source carets live
only in the native session's matching capture, never this packet or module.

The same C implementation provides point-to-stop, same-target and same-group Text/Text range coverage,
logical adjacency and physical visual navigation. Packet v12 includes explicit singleton blank cells; ABI14 includes
`litryn_edit_move` with exact signed i64 preferred x. There is no older-ABI fallback.
Construction derives bounded visual-line/placement indexes; movement queries allocate
nothing and access no source, font or live layout. One horizontal press moves one visible
position (co-located affinities of one boundary are one position, resolved to `after`);
Text carets cross into the adjacent Text of the same navigation group and move
vertically along the group's physical lines; other vertical semantic ties refuse. JavaScript supplies SVG-transformed input, opaque IDs and committed
text; it does not implement containment, ranges or source mapping. See
[FORWARD_EDITING](FORWARD_EDITING.md#native-boundaries-and-selection) for eligibility,
bidi/wrap, ambiguity, source planning and post-caret relocation. Caret geometry is not permission.

Scoped Paragraph split/join intentions use existing opaque stops and are sent to the
native source host. They add no geometry, scope/Paragraph handles, source positions
or mutation functions to Wasm. Flat packet v14 (the import form of publication packet v15) and bridge ABI14 are the sole accepted forms; see
[the forward Content contract](FORWARD_EDITING.md#scoped-paragraph-structure).

Persistent empty Paragraph regions use actual final strut-only page/line boxes and
semantic occurrence ancestry for component inspection without a Text mapping. A
blank edit cell has cluster SIZE_MAX, zero logical length, full-measure hit width,
kind BLANK_PARAGRAPH and one even stop at the column/body left. Its odd slot is invalid. Packet v12
uses cell kind bits 2..3 (01) for this kind and u64-max for the absent cluster; flags, region
association and singleton target invariants are validated atomically. Packet v7 and older are
refused. Point returns the sole stop; collapsed range has no highlight; adjacency
returns NONE. Plain visual moves may cross an adjacent persistent blank or adjacent Text within one
proved navigation group. Blank cells can be interior highlights in a Text/Text range, but cannot be cross-target endpoints. Wasm ABI14
contains only detached queries, with no structural planner or source positions.

Vacant GAP interaction is separate from persistent empty blocks.
Cell kind bits 2..3 use 10 for VACANT_GAP; 11 is invalid. Bit 4 selects the
right singleton edge for GAP only; RTL/suppressed flags are Text-only. A GAP has
zero logical length and no cluster. Positive hit rectangles have a matching GAP
inspection region (kind 4), TARGET state, and enclosing component contributors.
A zero-width GAP cell has no point-hit region and exists only for exact relocation.
GAP queries never move between targets. GAP staging is after display creation and adds
no text, Paragraph, strut, glyph, or block extent. Authority requires zero-child supplied Content; space/tab-only authored Paragraphs
are deferred. Overlapping collapsed-whitespace mappings remain valid, and staging
retains all contributing components conservatively. No-line results remain noninteractive.

The cross-target range index orders cell IDs by opaque navigation group and logical
start, with per-group prefix maximum ends. Binary search plus selected/tied-record
inspection costs O(log N + K), with no query allocation. Blank cells remain distinct
at shared logical offsets; boundary-equal blanks are included only between the Text
endpoint lines. GAP cells and different groups never contribute. Source mutations
independently revalidate the exact current forward and scoped authored interval;
logical geometry is not a source-position oracle. One allocation retains two size_t
values per cell (16 bytes/cell on a 64-bit host), plus one owner pointer. This storage
is included in total native owner bytes; the existing 152-byte/cell visual indexes
and their navigation storage accounting are unchanged. Packet cells remain 96 bytes.

### Turned cells

A turned line's text cells (on a path; in a turned table cell) keep their unturned geometry, the
cluster's interval and the line's block extent, so ranges, adjacency, word moves and Left/Right
read them as an upright line's: Left and Right move in the line's own order, along the path
(on either side of it). Each carries a bend (`litryn_native_edit_bend`): the
axes its glyphs stand in (a turn to the unit direction t is `(tx, ty, -ty, tx)`), and where its
anchor (its cluster's advance midpoint on the baseline) stands, the same `place` and `anchor` the
glyph geometry used for its glyphs (`litryn_glyph_turn`), carried in the draw styles. The index
keeps a bend per cell only on a page that has a turned cell (in that page's chunk, cell flag
`bent`); a turned line is never signed, so its chunk is never matched or moved.

- **Caret ends**: `litryn_native_edit_stop_ends` gives a stop's ends, (x, top) and (x, bottom)
  through its cell's bend (Wasm stop fields 10 to 13): the caret stands at its glyph's edge,
  turned with it, the length of its line's depth. Upright stops give x, top and bottom.
- **Highlights**: `litryn_native_edit_cell_corners` gives a cell's four corners through its bend
  (Wasm cell field 8 says it is bent; 9 to 16 are the corners), drawn as a polygon.
- **Points**: the point tree holds a turned cell by its turned bounds; at the leaf a point is in
  the cell only inside its turned quadrilateral, tested exactly (signed 128-bit cross products),
  and its nearer edge is read along its turned block axis. Turned cells overlap inside a bend:
  where two of them hold one boundary (one cluster's end, the next one's start) the stop is the
  earlier cluster's end (`after`); two other stops there are ambiguous.
- **Line boxes**: a turned or suppressed cell is not held to its line's box (a quarter-turned
  cell's unturned lines stack past its row).
- **Packets**: a turned cell's first region is an outline equal to its turned bounds
  (`litryn_turn_bounds`), which decoding checks with its bend.
- An empty line on a path holds no caret (no blank or hard-line cell stands on a turned line).
- Up and Down from a path's line go to the story's adjacent line with the stop's unturned x as the
  preferred x, as from any one-line frame.

## Detached word metadata

Flat packet v14 (the import form of publication packet v15) and ABI14 are the only accepted forms. The 136-byte
header identifies column geometry; the 96-byte cell retains its layout; navigation group remains u64 at byte 88.
Cell flags at byte 80 retain bits 0..4 and add two-bit logical-start annotation
at 5..6 and logical-end annotation at 7..8: NONE=0, WORD_START=1, WORD_END=2, BOTH=3.
Bits 9 and above refuse. Suppressed Text, blank and GAP cells require NONE at both
ends. RTL selects the physical edge independently; no slot or cluster is fabricated.
Structurally valid alternate word annotations are not packet corruption: the native
producer owns linguistic certification, and the packet contains no classified text.

The retained word-stop index supports `litryn_edit_word_move` in O(log W + ties),
with charged visits and zero query allocations. Only same-target Text stops are
eligible; distinct physical ambiguity refuses. This adds no source, planner, font,
Lua, filesystem or mutation export. Retirement, independent instances and memory
growth use the existing owner rules. Old packet v7 and bridge ABI 8 are rejected.
`litryn_edit_line_edge` (Home and End) answers from the group index's line records with no
storage of its own: the stop's line is every placement on its physical line within its navigation
group, an inline picture's or maths' (their own targets) among its Text's; a stretch beside a wrap
and a turned cell's line are physical lines of their own. Home takes that line's least logical
position, its start affinity preferred, End its greatest, its end affinity preferred, with a visit
charged for each placement read. It is ABI14's addition: the reader refuses ABI13 assets at load, so stale inspection assets
fail there and never as a silent refusal of Home or End.
The source transaction protocols remain the current application protocol. Platform input events
are handled outside this detached query module.

The native input adapter can consume the verified Chrome/Anthy
EditContext or Firefox/Anthy textarea terminal protocol. This adds no packet field
or query export: only the existing native caret rectangle positions the platform
input surface, and only opaque current stops accompany literal source requests.
Preedit adds no cell, glyph, line or paint. The [platform contract](FORWARD_EDITING.md#native-word-and-committed-input-adapter)
and [acceptance lane](VALIDATION.md) remain outside Wasm.

## Explicit story admission

The unified editor enables DIRECT_STORY capture for supported directly authored story
Text and persistent blanks. A direct
story region has ordinary and direct-source flags, no component contributors, no
layout-generated flag, and one independently admitted target. It never fabricates a
component or forward occurrence. Mixed/readonly overlap remains conservative; the
annotation cannot outrank another contributor. GAP still requires its existing unique
forward proof. The same direct-source flag also represents explicitly admitted
selected-story source under DIRECT_STORY; its source owner/body scope stays native.
No detached flag can turn root or story geometry into a forwarded input.
The flat form rejects v11 and older packets. Bridge ABI14 remains unchanged: its
exported query signatures and field selectors are unaffected.

The two-module `native_packet_replay_wasm` oracle replays real-font root point, word and range
queries after growth and retirement. Native mutation separately reacquires the tagged
current session authority; the detached annotation grants no source-planning API.

## Document policy integration

Configured spacing, expansion, tracking, optical origins and generated U+2010 marks
use packet v14 / ABI14's existing final positional/provenance facts. No field is
reinterpreted and no source setting or source coordinate is added to the detached
reader. Real configured and automatic-break packets are checked in two independent
modules, including word/range/point queries, growth, retirement and generated-mark
inspection without mutation permission. Bounded per-line policy diagnostics belong
to the private application wire, not the inspection packet.

The app supplies the packet's bytes themselves through `native-sections-v2`; standalone HTML
carries them as canonical base64. Both paths check the complete size and import the same packet
as a new ABI14 generation. The app path reads each page as the unit that carried it, keyed by its
digest between publications: bytes only, never a reader or owner. A publication loads its changed
pages from the frame's last generation, or its complete rebound packet when there is none. A
retired generation stays retired. This wrapper change adds no reader
capability; see [PUBLICATION_UPDATES](PUBLICATION_UPDATES.md).

The owning source/profile contract and remaining acceptance are in
[EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md).
