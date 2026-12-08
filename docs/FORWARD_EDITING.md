# Explicit forwarded Content editing

An explicit forward lens is permission, **not an inferred inverse**. The private
`doc.forward(input.body)` operation accepts only the direct native Content value
imported from a supplied field of the currently executing registered command binding.
The binding adapter checks the field's type/presence; the Content builder checks its
call, input ordinal, source identity/revision/length and authored Content reference.
Generated Text, sequences (including a singleton), presentation wrappers and an already
forwarded value refuse. A forwarded value retains the actual invocation and its declaration.

Forwarding adds a transparent graph node and occurrence metadata. It does not add
whitespace, typography, paragraph structure or a shaping boundary. Nested presentation
around a forward is permitted. A plain return of `input.body` has provenance but no
edit permission. Forwarding performs no source mutation.

## Capabilities and source planning

The detached evaluated view copies lens records and validates their supplied references
against its call/field records. It counts actual placements of each supplied Content
root, including ordinary unmarked placements. If an input appears more than once, all
its forwarding declarations are read-only. Distinct supplied inputs can each be edited
when placed once. Suppressed-only authored Text has no visual target. Zero-child supplied Content may
expose the separately proved vacant GAP described below.

`forward_targets` joins authored Text mappings to unique lenses. Its owned dense records
carry the complete Text handle, lens/occurrence and logical interval. Native capture
combines these facts with every cluster contributor. The inspection C query returns a
separate edit state: none, one target, authored without permission, repeated input, or
mixed suppliers. Component selection alone never grants editing. A generated/forwarded
ligature or combining cluster remains shared and has no unique visual edit target.
Outline overhangs and cells use the same semantic rule. Wasm executes this read-only
query; it contains no edit planner, Lua, font loader or source mutation export.

The native host resolves a target only in its retained current publication, then checks
epoch, generation, source revision, attempt, publication, evaluation and font namespace.
The scoped authored planner validates the current source/CST/authored association and
follows structural ownership from the exact supplied Content to the Text leaf. It can
cross native presentation wrappers, never another generic invocation. Range inclusion
is only traversal pruning, not proof of ownership. Root EditorView planners still admit
only their original root profile; scoped admission does not broaden them.

Complete, clean Text leaves grant Text targets. Canonical persistent blank markers
have a separate singleton target described below. Hidden/comment gaps refuse.
Authored HardBreak atoms retain exact whole-atom source boundaries; suppressed
SOURCE_BREAK records cover their logical interval without granting caret stops.
Within that target, exact native cluster-edge
selections support insertion, replacement and deletion. Replacement is strict UTF-8,
at most 65,536 bytes, without CR, LF or NUL. Empty replacement requires a nonempty
selection. The ordinary planner retains its empty-Text/block refusals. Existing literal
encoding handles syntax-bearing punctuation, command/comment delimiters and whitespace. The finalized
edit footprint must stay inside the authorized Text source envelope; otherwise it
refuses before mutation. Root editing APIs retain their existing root-Content behavior.

A visible no-op keeps original source spelling, revision, evaluation, publication and
selection, including noncanonical escapes. One admitted edit applies one transaction.
Precommit refusal leaves source/frame intact. After commit, derived failure never rolls
source backward: last-good paint becomes stale with inspection and editing disabled.
A local retry can rebuild without recommitting. Every edit currently performs reference
reevaluation/layout; no incremental execution or typing-frame-rate claim is made.

## Scoped Paragraph structure

The permission root is the exact supplied Content in one unique `doc.forward`,
while a Text target and native stop identify an operation site. The native host
revalidates the complete frame association, forward declaration, direct Content
reference and current source/CST/authored ownership for every intention.
`litryn_authored_content_scope` serves both literal and structural planning;
there are no additional scope IDs in paint, packets or Wasm.

A story's Text collected by `\endnotes` (the body of an `\endnote`, set where `\endnotes`
stands, [LANGUAGE](LANGUAGE.md#notes)) keeps the story's authority but is planned with the
note's body Content as its scope (`litryn_forward_target.scope`), never as part of the
paragraph around the note's mark. A range whose ends lie in two notes, or in a note and the
text, has no one scope and is refused before planning.

Unmodified trusted noncomposing Enter accepts a collapsed caret or one noncollapsed
Text-target range. For a collapsed caret, MIDDLE retains
its existing populated-side, scalar, whitespace, escaping and fixed presentation
restrictions. START/END creates a persistent `\blankline` before/after the populated
Paragraph. The root EditorView's transient-gap optimization remains root-only.
Modified Enter and Shift+Enter refuse; no literal newline fallback exists.

Selected Enter accepts a noncollapsed same-target range or Text endpoints in different
independently editable targets under the same unique forward. Scoped acquisition shares
the root same-Paragraph/document range implementation, including fixed wrappers,
whitespace shielding and source hazards. The optional editing-layer coordinator shares
Unicode endpoint, deletion-survivor and replacement-seam certification with EditorView;
core has no utf8proc dependency. It plans one batch, never deletion followed by Enter.
An empty left or right result is a canonical persistent `\blankline{}`; whole selection
produces two markers. The root right-vacancy policy is unchanged. The post-caret is the
start of the right retained Text or marker with BEFORE_NEXT affinity. Fresh exact
relocation permits typing without a click. Blank/GAP endpoints, selected HardBreaks,
unsupported constructs and unrepresentable source endpoint affinities still refuse.

Collapsed Backspace/Delete first query logical same-target adjacency. Only NONE
submits DELETE_BACKWARD/DELETE_FORWARD. The host independently requires an exact
visible Paragraph edge. It removes one immediately adjacent blank marker first;
only when none exists may it join an immediate supported populated Paragraph in
the same Content. It never searches past a generic command, recovery child or other input. Noncollapsed deletion uses the existing Text route or the Unicode-certified scoped document-range deletion route. HardBreak-only and whitespace-only operands refuse.

The authored layer shares the existing Paragraph break/split mechanics and formatted
join stage with the root source editor. Current Content placement replaces the
root-only ownership check; it does not add a weaker splitter or widen presentation
admission. Strong/Emphasis keep their established behavior. Unsupported Style
properties, comment seams and command attachment hazards retain existing refusals or
proved shielding.

Both delimiters and BODY interior come from current authored origins. After all
shielding/finalization, the complete plan footprint and every deletion/insertion
site must lie inside that interior. The enclosing command/header, braces, other
arguments and outer prose are protected. Insertions at an interior endpoint do not
consume its delimiter. Same-target Text replacement retains its stricter Text-envelope check.

The session's line-ending policy defaults to LF and is validated on creation. It is immutable
and chooses only newly emitted separators; existing BOMs, CRLF and unrelated bytes are
untouched.

The common coordinator stages all finalized plan edits in a caller-accounted temporary
array, bounded by the existing 1,024-edit session limit and aggregate storage cap.
It calls `litryn_live_apply` once while the plan owns every insertion payload. A
formatted populated join can have several edits but still commits one revision.
Precommit refusal preserves frame/selection/preferred x. Every committed structural
edit may rebuild the frontend and reevaluate/shape/layout the entire document.
Exact planner post-source evidence alone can relocate into newly derived targets;
a split uses BEFORE_NEXT at the right Paragraph start, and a join uses the existing
content-side AFTER_PREVIOUS caret. No match clears selection. Postcommit derived
failure retains the new source, retires old interaction and permits same-revision retry.

Scoped acquisition bounds source bytes and the current syntax record count before
structural work, then caps charged authored/syntax/profile/fragment inspection and
context bytes before publishing a plan. These conservative limits reuse the scoped
100,000-record/1 MB budgets and the established planner passes; no incremental
reevaluation claim is made. Scope lookup inspects only the selected Content's children
and selected Paragraph neighborhood. Root EditorView locality stays unchanged.

The editor generated-content example exercises supplied multi-paragraph Content.
Arrow/Shift+Arrow navigation and zoom remain detached queries: no mutation request,
frontend work, Lua, shaping, pagination, outline extraction or new publication.

## Native boundaries and selection

The display capture retains final per-line bidi level/direction, without edit authority.
The separate `native_edit` owner copies cells in final visual order and builds spatial
and per-target logical indexes. A stop exists only at a pure eligible target's final
shaping-cluster edge. Ligatures and combining sequences have no invented interior stops.
LTR visual left/right map to logical start/end; RTL reverses that mapping. Generated,
repeated, mixed and discretionary material supplies no stops. Zero-width cells are
ambiguous; outline inspection alone does not select a coincident logical boundary.

The native-only capture maps each edge through actual item/fragment contributors.
Literal-byte interiors require a UTF-8 boundary and exact source/logical byte lengths;
escaped/atomic spellings expose their outer boundaries only. Collapsed whitespace maps
to the complete admitted source group. Suppressed wrap spaces can bridge a range but
supply neither stops nor highlights. So can a target's cluster that shows nothing of its own
(an untaken soft hyphen: zero width or display-empty, with no region) or only generated
material (a taken soft hyphen's hyphen): the caret stands on either side of it, never inside,
adjacency passes over it, and Backspace after it or Delete before it removes its whole source
(`\-` or U+00AD). Any other cluster needs its own region's edit target.
An inline object (LANGUAGE_12 §5) is one cell of a target of its own (OBJECT, owned by its
construct): its two stops are the construct's ends, never inside it. Backspace after it or Delete
before it is a range over that cell, or a collapsed action from the text's stop beside it, and
either plans the construct's deletion through the anchored planner; any other edit at its stops
(typing, Enter, Backspace before it) is the neighbouring Text's at the same source byte. Where no
displayed Text is beside that end (an object last or first in its paragraph, beside a scope or
another object, or before an edge space layout suppresses; in a collected endnote's body, whose
Text is planned on its own, at either end), typed text, pasted text and a cell's
Enter are written at that end of the construct by `litryn_authored_anchored_type_plan`, encoded as
typing writes it (an edge space explicit, `\|` in a row's body), the caret after it; it refuses
where the text would join the source beside it (a literal opener after the construct, a comment
opened at a line's start), and Enter and Backspace before it there refuse. Its mapping's provenance is the construct's whole origin, authored;
generated content still supplies no stops.
No source position is transmitted to Wasm. Inline maths (LANGUAGE_12 §12) is such an object too: its OBJECT target's stops are the
ends of its whole `\( … \)`, and the anchored delete plan removes it whole.

The point query first requires the complete inspection-region union to identify one
eligible target, then chooses the nearer cell edge. Midpoints/conflicting overlaps
refuse as ambiguous. Cells use half-open positive-area intervals. Same-target ranges
normalize in logical/source order, including reverse drag and disconnected bidi/page
coverage. Missing/mixed intervals prevent crossing. Range and adjacency queries use
logical indexes; queries allocate nothing and never consult source or invoke providers.
Backspace/Delete use one adjacent admissible cluster interval, not necessarily a scalar.

Soft-wrap placements retain separate stop IDs and BEFORE_NEXT/AFTER_PREVIOUS affinities.
After commit, only the actual plan's post-source caret can relocate selection: source ID,
new revision, exact position and affinity must match exactly one newly eligible stop.
No old target/stop index is reused. No match or multiple matches publishes the frame
with no selection. Pending evidence can survive derived failure for same-revision retry;
another source commit clears it. The shell applies relocation only after fresh adoption.

## Persistent empty Paragraphs

Exact canonical authored core `\blankline{}` is admitted as a nonexecuting block.
It retains the marker handle, first command WHOLE origin, authored occurrence and
inherited typography context. Realization closes an open ordinary Paragraph and
publishes a distinct PERSISTENT_EMPTY record with zero UTF-8, items and mappings.
Ordinary accidental empty Paragraphs are still discarded. Consecutive markers may
share a logical offset; their semantic ordinals, occurrences and native lines differ.

The ordinary lower stack produces zero scalars/runs/clusters and one terminal break,
one empty physical line, and normal strut-only geometry. Normal block spacing and
pagination apply. The paint owner emits no glyph, outline or text for this block.
No fake whitespace, source mapping, font callback or typography scope is added.

Blank target construction independently reacquires the current marker as an immediate
child of the exact uniquely forwarded supplied Content. Generic ownership barriers,
repetition, missing permission, malformed markers and unsupported comment ownership
refuse. Component ancestry can select an enclosing component without granting editing.

A BLANK_PARAGRAPH cell uses the actual page/line box and native body interval as its
hit area. Its only stop is at x=body_left with private marker-command-start/BEFORE_NEXT evidence.
The odd dense slot is invalid padding with no source position. Point anywhere inside
the cell selects that stop; range(stop,stop) is collapsed and logical adjacency
returns NONE. Plain arrows can enter/leave it through the checked navigation group
described below. Blank-to-Text endpoint selections remain unsupported; blank cells may be interior highlights.

Enter on a blank creates one following persistent marker and relocates to it. Nonempty
single-line committed Unicode replaces the exact marker through the existing literal
encoder and relocates to Text. Empty replacement refuses. Backspace/Delete removes
one marker through the shared directional correction planner, preferring the previous/
following same-Content destination respectively. Removing a sole marker may leave `{}`;
that result may relocate to a freshly proved GAP when exact geometry exists. One event never removes a marker and joins Text.

All these routes reuse the common Content scope, separator/hazard primitives and
final footprint proof. POST_BLANKLINE relocation requires one current unique target
matching source ID, new revision, exact command start and BEFORE_NEXT. POST_TEXT keeps
its existing exact match. No match or multiple matches clears selection; no old ID or
nearest-geometry fallback is used. Same-revision postcommit retry retains this evidence.

Independent positive limits bound persistent empty records (10,000), blank targets
(10,000), blank cells (10,000), singleton stops (10,000), aggregate records, visits and
storage. The query owner allocates nothing during point/range/adjacency/movement.

## Native visual keyboard navigation

`litryn_native_edit_move` queries only the detached current owner. Left/Right move
through physical x order on a native line, then the previous/next physical line
containing the same target, including across pages. Producer cluster order breaks
coincident-x ordering, followed by that cluster's left/right edge order. It never
uses logical/source order to establish visual order. `litryn_native_edit_adjacent`
remains the separate logical service for collapsed Backspace/Delete.

All valid dense stop IDs survive, but one arrow press moves one visible position.
The two affinities of one logical boundary in a target (`same_boundary`) are one
arrow position: a horizontal step skips the other-affinity stop of the current
boundary. When two such stops are co-located (same line and x), the step lands on
the `after` member. Soft-wrap trailing/leading placements on different lines remain
distinct steps. Every successful horizontal step strictly changes the retained visual
rank; the read-only observation seam reports stop IDs, and the native oracle checks
a complete finite traversal and its reversal. There is no subpixel displacement or
cycle.

When the current target has no further placement, a Text caret continues into the
adjacent Text of the same navigation group in group visual order (for example from
plain text into a `\strong` run). Group logical offsets are display-global, so the
neighboring Text's edge at the shared logical boundary is not a new position and is
skipped to that Text's next placement. Shift+arrow ranges still stay within one
target. Equivalent same-affinity duplicate records cannot
be constructed: the existing per-target nonoverlapping logical interval validation
rejects them. No compatibility IDs or canonicalization map are introduced.

Up/Down from a Text caret select the nearest x on the physically adjacent line of
its navigation group, from any Text or blank target there; only when that line has
no candidate does the target-local search continue to the previous/next native
physical line containing this target (for example a threaded frame on another page).
"Adjacent" is reading order: across a frame's columns, a split paragraph's lanes and the bands
around a spanning paragraph alike, Down at a column's or lane's last line goes to the next one's
top and Up at its top to the previous one's last line, each line visited once and Up retracing
Down; a span's last line goes down into the first column of the band below it, the nearest x on
that column's line, and a column's top line up to the line before it in reading order, not to the
span above. Only the stretches of one row beside a wrap are one step, the nearest x among them.
Exact unsigned differences represent the full signed Q31.32 distance. All records at
the minimum distance are inspected. The two affinities of one co-located boundary
resolve to the `after` member; other different logical meanings or x coordinates
tied at that distance return AMBIGUOUS. NONE, AMBIGUOUS, and operational
failure leave the browser's last proved range and preferred x unchanged.

The shell retains one signed i64 preferred x as a BigInt. Pointer selection,
horizontal movement and successful post-edit relocation reset it from the focus;
vertical movement preserves it across intermediate destinations. Escape, stale-frame
retirement and pagehide clear it. No browser pixels, text geometry, textarea selection,
font access, source access, callback, Lua, allocation or layout participates in a move.

Shift keeps the anchor and moves only focus within its target, then uses the existing
native range query for disconnected highlights. A sibling-target destination is
explicitly refused before the range query; selection and preferred x remain unchanged. An unmodified arrow starts at the current focus,
takes one step, then collapses both endpoints to the destination. If there is no
proved destination the existing range remains intact. Trusted, noncomposing keydown
handles only plain/Shift arrows; Ctrl/Alt/Meta navigation is refused. Arrow events
always prevent the input sink's default movement and send no edit POST.

The owner retains the existing target-local visual index and a separate navigation-group
index. Capture copies each independently admitted target's current `forward` identity
into every cell; component identity and geometry cannot create group membership.
Mutation target identity remains the sole range partition. Navigation group is a
publication-local, read-only movement partition, not an authored handle or permission token.

The original same-target move runs first. CARET, AMBIGUOUS and operational failures
return unchanged. Only NONE permits fallback, and GAP remains isolated. Horizontal
fallback inspects exactly the immediate group predecessor/successor, requiring a
different target, a transition touching BLANK_PARAGRAPH, and the same or immediately
adjacent physical line. It never searches past another placement. Group order is
line/native x/final producer cell/edge; a successful horizontal move changes rank.
Vertical fallback requires exactly physical line -1/+1 in the same group. It selects
the nearest eligible x, retaining the original preferred column through a blank's
x=body_left. Semantic/affinity/x/target ties are AMBIGUOUS. No physical line is skipped.
Direct Text-to-Text crossing and cross-forward movement remain refused.

Within one target, Up and Down step by line in reading order, except that the lines of one Text
on both sides of a wrap, sharing a band, are one row: a step lands at the nearest x in the row. A
split paragraph's lanes keep reading order: a lane's lines, then the next lane's, then the next
column's lanes, and Up retraces Down. Lanes of one line each share a band too, yet each is a line of
its own: a line whose line box is exactly its own height (a lane's band) continues no row, while a
line beside a wrap has its column's height. Two cases are not told apart: a both-sides wrap in a
column exactly one line tall steps stretch by stretch, and one-line lanes of unequal line heights
can still merge the shorter ones into a row.

Both indexes reserve two placement slots and two inverse slots per cell. The target
index adds at most one three-size_t line record per cell; the group index adds one
four-size_t line record. On the native 64-bit host this is 152 retained index bytes
per cell (72 target-local plus 80 group bytes), with six index allocations. Suppressed
cells retain no valid placements. The index builds from the caller's cells (a
`litryn_native_edit_cell` holds page, line and length in 32 bits) and keeps them in page chunks
(LIVE_PUBLISHING, native records by page): each run of consecutive cells on one page relative to
it, 64 bytes a cell (target, line, cluster, start and navigation group in 32 bits relative to the
segment's bases), read by value with every number made global (`litryn_native_edit_read_cell`, a
`litryn_native_edit_segment`, or a `litryn_native_edit_reader` in constant time while reading in
order); `litryn_native_edit_get` returns a view without cells. Adopted cells are packed and freed
on success and stay the caller's on refusal. With a records allocator that outlives both captures
(`litryn_live_native_policy.records_allocator`), the capture makes its chunks page by page and a
page matched to the story's last capture keeps that capture's chunk when every cell, placed with
the new page's bases, equals the one there, word edges included (they are not in the page
signature, and a changed paragraph can move them on a matched page); the index checks the same
equality again on assembly (`litryn_native_edit_assemble`) and holds its own reference on each
chunk. Verify captures cold, sharing nothing, and compares every cell. The widths are representation widths: the capture,
the scene, the packet reader and the chunks refuse past them. Project-owned heapsort and construction reservations
bound all work. Same-target horizontal queries retain two visits; cross fallback uses
at most four. Vertical queries use binary search and outward inspection of tied or
ineligible records on the indexed destination line: O(log stops-on-line + inspected
records). No constant-time vertical claim is made. Total storage and navigation storage
include both indexes; navigation records count placements in both indexes. No query
allocates, calls a provider, or accesses source/live layout.

The arrow and word indexes exist only where carets move: the inspection module builds them
from the packet. The editor worker, whose index only locates, ranges, steps to the adjacent
stop and reads stops, creates its owners with `without_movement` in the edit limits (set by
`litryn_live_native_policy.queries_elsewhere`); there `litryn_native_edit_move` and
`litryn_native_edit_word_move` refuse with an invalid argument, every other answer is the same,
and navigation and word storage are zero. At 440 pages that skips about 85 ms of the editing
index's 140 ms per edit. The capture reserves its cells and stop sources exactly at their bound
and hands the cells to the index (`litryn_native_edit_adopt`) instead of copying them, about
120 MB per capture at 550 pages; on any refusal the capture still owns them. Nor does the
worker's index build the bounding tree point queries search (`without_points`; points come from
the inspection module too): two boxes per cell rounded up to a power of two, about 170 MB at 550
pages, so the worker's peak fell from 3.49 to 3.17 GB and its idle size from 1.47 to 1.30 GB.

Flat packet v12 (the import form of publication packet v13) appends the navigation group to the 96-byte cell record. Only inspection
bridge ABI 11 is accepted; `litryn_edit_move(stop, direction, preferred_x)` uses i64/BigInt.
The application wire carries the native edit intentions described below. An old reader generation
answers nothing once retired, and fresh relocation uses exact private source evidence, never an old ID.
Scoped middle Enter and populated Paragraph joins use the native mutation host.
HardBreak insertion, arbitrary nonempty-Content gaps and whitespace-only authored
Paragraph editing remain deferred; existing hard-break Text is editable.

## Application transport and bounds

The current two-pane application uses the single session and wire contract in
[EDITOR_APP](EDITOR_APP.md). Forwarded-input guarantees remain native engine services,
exercised through current native tests and editor journeys.

A session accepts at most 1,000,000 explicit edit operations, including no-ops. Forward
nodes charge ordinary graph node/edge/visit budgets and their own work count. Target
capture admits 10,000 targets, 200,000 mappings, 2,000,000 visits and 64 MB storage;
scoped planning separately bounds authored ancestry and syntax inspection to 100,000
records, with a 100,000-fragment cap and 1 MB source/context admission. Projection
reserves both traversal allowances before each scoped query, then charges actual visits. The aggregate
session allocator charges these owners, old/candidate frames and temporary plans. Packet,
query, source, font, HTML and provider limits remain those of the native host. The worker
reports planner records, context bytes, allocation calls/bytes, edit count/insert bytes
and operation count separately from evaluation/shaping/outline work.

The frame owns detached semantics, targets, source bytes, paint and query data together.
Queries do not consult a live source, parse, allocate frame structures or execute Lua.
Mutation alone reacquires the live frontend under the checked publication association.
Provider, Node and browser storage remain separate from native allocator accounting.

Source mappings and component hits alone remain insufficient authority to edit.

Editable frame capture caps 10,000 targets, 400,000 dense edge slots, 200,000 cluster/index
records, 64,000,000 construction visits/reservation, 2,000,000 query visits,
200,000 selection regions and 64 MB temporary/retained
storage. Slots of suppressed cells are invalid, never fabricated stops. Inline maths broken
across lines (LANGUAGE "Maths") has one cell where it ends and, on each earlier line, a
continuation cell (packet flag 2048) with the same logical range, after it in target order: its
slots are invalid too, it takes no part in a range's cover, logical order or word edges, a range
holding the maths returns it for highlight, and a point on it answers the maths' own cell's stop
on that side (before or after the whole maths), or nothing on a page that holds only its earlier
pieces. Pages assembled from section chunks put a continuation and its own cell in order by
sorting, never by the chunks' fast order check. Private source
records share the exact captured dense namespace. The packet contains only public geometry
and logical indexes. Construction, source planning and query work remain distinct from
evaluation, shaping and outline counters. Construction reserves a checked conservative
heapsort/tree/target-index work bound before record validation, separately from point/range
query limits. The worker query-byte report includes retained
component inspection, editable logical/visual indexes and private source-caret storage. Indexed point/range/adjacency/movement queries have
explicit visit/output limits and preserve complete outputs on failure.

## Source-backed vacant supplied Content

GAP is a third target kind, distinct from Text and persistent `\blankline`.
Authority requires the exact current supplied Content of a unique direct forward:
CONTENT kind, zero flags/issues, zero children, checked OPEN/BODY/CLOSE origins, and
CAPABLE sole scoped slot 0 of 1. The shared gap query supplies the canonical source
position. `{}` and admitted blank-line trivia retain every existing byte. `{ }` and
`{\t}` contain authored Paragraph/Text children and are deferred; suppressed visible
output does not erase authored structure. Comments/opaque trivia remain barriers.

Logical placement uses completed occurrence-subtree evidence and final mappings,
including explicit zero-output mapping positions. Predecessor/successor boundaries
must agree; zero-output wrapper chains inherit only proved same-component positions.
Construction is linear in occurrences/mappings/Paragraphs, not a scan per lens.
Geometry staging sorts final cluster edges once and searches them per GAP. Adjacent
logical units are located through the item partition; every covering mapping piece
is inspected, including valid overlapping pieces of collapsed whitespace. Component
preorder extrema conservatively preserve all suppliers. An enclosing component must
contain every supplier; a mixed edge is omitted without rejecting the valid frame.
Work is O(C log C + C log I + inspected mapping pieces + F log C), plus linear line
capture and O(F log F) placement ordering, with every operation bounded by the visit
allowance. It does not claim constant-time construction.

A GAP receives a cell only for one exact `(page,line,x)` cluster edge. Shaping interiors,
differing wrap/bidi placements and no-line results refuse. Identical physical evidence
can collapse. The hit interval uses only unoccupied line-edge space; otherwise the
cell has zero width and cannot point-hit. No Text, Paragraph, strut, cluster or glyph
is manufactured, and paint/layout/pagination remain unchanged. Inspection and editing
copy the same operation-local geometry staging owner. The right-edge singleton flag
is independent of RTL. Invalid padding slots have no private source evidence.

After full frame/scope revalidation, nonempty single-line UTF-8 (of any length) uses
the existing literal encoder and returns POST_TEXT. Enter inserts one canonical
persistent marker and returns POST_BLANKLINE. Both deletion intentions at a GAP are
source no-ops. Removing a sole marker may return POST_PARAGRAPH_START: relocation
requires one new GAP stop with the exact source identity/revision/position and
BEFORE_NEXT affinity. No old ID or nearest geometry survives publication replacement.
Missing/ambiguous geometry clears interaction after a successful source commit.
Finalized footprint and every edit remain inside the supplied BODY, including endpoint
insertions without delimiter consumption. Precommit failure preserves source/frame;
postcommit derived failure preserves the new source and retires interaction until an
exact same-revision rebuild succeeds.

The host caps GAP targets and cells at 10,000 each, shares the 10,000 singleton-stop
cap with persistent blanks, and bounds temporary geometry staging to 2,000,000 records,
96 MB and 64,000,000 visits. Logical-index and geometry-staging bytes/visits are measured
separately. Packet storage, dense private source records and retained query indexes
remain charged by their existing owners. GAP point/range/adjacency/move queries allocate
nothing; collapsed range has no highlight, adjacency/movement return NONE. Movement involving GAP and blank/GAP endpoint ranges remain future work. Flat packet v12 and ABI 11 are exclusive;
the current application protocol retain their existing edit-intent envelopes.

## Ranges across Text mutation targets

Drag and Shift-click may extend between Text targets in one current unique forward.
C validates detached range geometry; JS does not compare groups or inspect source.
The selection target is its anchor target. A range is collapsed only when target and
logical boundary both agree. Shift+Arrow remains target-local, and direct Text-to-Text
plain-arrow movement remains deferred. Refused extension preserves the last proved
range and preferred x.

A separate bounded logical group index yields disconnected Text highlights and every
interior persistent blank, including consecutive markers at one logical offset.
Generated/read-only visual holes do not grant source authority. Both endpoints must
be nonsuppressed Text stops; equal-logical different-target endpoints refuse.
The query costs O(log N + selected/tied records) and allocates nothing. Construction
uses project-owned heapsort and charges the extra two-size_t-per-cell allocation and
work reservation. Same-target queries and navigation keep their existing algorithms.

At mutation time `forward_range` checks the current view/source/target associations,
one UNIQUE forward and its exact Content. Scoped acquisition proves both endpoint
Text owners and the supported selected child interval. The same `editor_range`
certifier serves root EditorView and this optional editing coordinator. Its deletion and
replacement projections are windowed: block structure in a block's flow that a blank line or `|` parts from the range (a
heading, list, figure, table, listing, note, `\endnotes` or nested block) is an opaque neighbour,
never projected ([EDITING_PROFILES](EDITING_PROFILES.md#presentation-flow-profile)), so a
paragraph beside it is planned alone; structure the range reaches still refuses. Replacement,
deletion and Enter use the existing authored range planners, then check the entire
footprint and every edit against BODY delimiters. Complete deletion retains one
persistent blank; Enter persists either empty result side. No generated output is
inverted and no navigation group alone authorizes source mutation. One transaction
commits one revision; source-first failure and exact fresh relocation remain unchanged.
Packet v12 / ABI 11 carry the current native cells.

## Native word and committed-input adapter

The native reader requires packet v12 / ABI 11.
See STATUS for acceptance limits. Ctrl+Left/Right on Windows/Linux and Option+Left/Right
on macOS call logical word-backward/forward in C. Shift uses the existing range query
within the same target. Final evaluated target bytes are classified by the pinned
Unicode-18 default word algorithm, without locale dictionaries or Intl.Segmenter.
Only existing cluster-edge stops are candidates. Blank/GAP word motion is NONE;
ordinary physical arrows and blank traversal keep their existing policy.

Trusted cancelable paste reads only synchronous `clipboardData.getData('text/plain')`.
The nonempty, well-formed payload is bounded to 65,536 UTF-16 code units before
CR/CRLF normalization, then to 65,536 UTF-8 bytes. LF becomes a literal hard break;
NUL and other controls except tab refuse. It uses the checked literal replacement route, including current Text/Text ranges,
collapsed marker and GAP insertion. Empty paste never deletes a selection.
No clipboard HTML, DOM text, source slicing, copy/cut or asynchronous clipboard read
supplies authority. Trailing paste input events cannot resubmit.

The publication-owned IME adapter has IDLE, COMPOSING, FINALIZING and CANCELLED
states. It captures one eligible selection and keeps bounded transient preedit.
No preedit, candidate key, sink-value diff, or end event alone grants commit.
The existing native coordinator independently revalidates the captured opaque stops.

Two terminal protocols have real OS/browser witnesses:

- Firefox 157 / IBus/Anthy textarea: trusted nonempty `compositionend`, then trusted
  noncomposing `input insertCompositionText` with the associated final payload.
- Chrome 154 / IBus/Anthy EditContext: trusted `textupdate` with a bounded nonempty
  event payload, immediately followed by trusted `textformatupdate` with no formats,
  then trusted matching `compositionend`. Only this complete sequence consumes the
  pending final. Preedit updates with nonempty formats do not commit; empty updates
  cancel; blur/end without a fresh update does not commit.

The EditContext surface is feature-detected, focusable and labelled as a textbox;
it is neither contenteditable nor a document mirror. Its buffer is cleared only as
transient platform cleanup and is never read for a submitted payload. Control and
selection bounds use the already-authorized native caret rectangle. No preedit
character geometry, native paint, source position or accessibility document model is
fabricated. Browsers without EditContext retain the textarea route. Availability is
not proof that an unfamiliar platform sequence is admitted: unknown orders refuse.
Chrome's textarea/input/contenteditable untrusted ends remain unsupported, including
the legacy CDP probe. Legacy `textInput` remains diagnostic only.

Current focus, captured selection, publication and host eligibility are checked before
consuming intent and submitting exactly once. Nonempty formats, character-bound
updates, intervening keys, pointer/focus/selection changes, supersession and retirement
invalidate a pending EditContext final. Empty completion, Escape, invalid payload and
untrusted completion never delete a selected range. Duplicate finals cannot recommit;
an independent trusted gesture or fresh publication permits identical ordinary text.
Pointer movement during preedit conservatively cancels the intent, including
movement in the outer live host. Firefox can emit its terminal pair before
pointerdown/blur; waiting for those later events is insufficient. This intentionally
refuses a pending composition even if the pointer only moves without clicking.
Candidate Enter cannot split a Paragraph. Source relocation and postcommit failure
semantics remain identical to typing. These are tested platform protocols, not a claim
of universal IME or accessibility support; see [platform validation](VALIDATION.md)
for the truth table, source audit, current evidence and remaining release gates.

## Margin-aware native targets

Source page rectangles determine layout before capture. Text positions and all native
queries use paper-local coordinates. A persistent blank spans body_left..body_right
and its singleton is at body_left. GAP free hit intervals never enter margins; a
caret at body_left has no leading free interval. Empty paper margins create no target.
Exact relocation, word/range/navigation authority and both trusted IME terminal
protocols are unchanged. Source mutations preserve document options. See [PAGE_LAYOUT](PAGE_LAYOUT.md).

## Unified editor versus reference permission

The application additionally enables explicit DIRECT_STORY targets for eligible story
text and persistent markers. It does not rewrite source with Lua or synthesize
forward records. Targets refer to tagged current authority records; story-to-forward
and different-forward ranges refuse.
Bold/Italic use native capability queries, shared wrapper planners and exact fresh
two-endpoint relocation. Source syntax edits use a separate projection capability,
never a fallback from a refused visual operation. See [EDITOR_APP](EDITOR_APP.md).
