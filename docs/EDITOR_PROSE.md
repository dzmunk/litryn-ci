# Native paragraph and publication reuse

Text belongs to a declared owner ([AUTHORING](AUTHORING.md#the-root)); a report is one
`\paginate`, and what follows applies to any paginate or story, whatever it is called.

## Owned native selected plans

The editor now retains one successful generation of independently owned,
paragraph-relative selected-plan values downstream of current evaluation. It does
not retain the optimizer or its borrowed shaping/hyphenation/source chain. The
paragraph's text, styles, composition and current candidates, with the fonts' identity, establish
the exact key; selected ordinary
composition, reconstruction and all adjustments replay against current owners.
Geometry, pagination, source capture, packet and interaction identity are fresh.

The complete contract and bounds are in [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#owned-selected-plan-reuse).
Keys compare exact bytes after hashing, including resolved styles, language, native
shaped geometry and opportunities, measure, product policy and immutable resources.
An earlier paragraph moving later material does not recycle source offsets or page
positions. Effectful Lua evaluation always runs; generated/forwarded permission is
reacquired independently of the cached plan. No arbitrary callback is memoized.

The store uses the live session allocator and its unchanged quota. It retains at
most 32 MiB of key bytes, 16,384 entries and 16,384 selected lines per generation, with
one bounded staging generation. Saturation withholds reuse locally. A new document
or font owner releases it; width/profile/style/language changes miss by value.
The original cumulative admission still reserves cold-equivalent search work.
Diagnostics distinguish avoided work from physically executed search.

Run with `LITRYN_NATIVE_PLAN_REUSE=off` for the same-build uncached control (default
`on`). This process diagnostic changes no source setting. `selected-plan-v1` is an
additive manifest capability and snapshot diagnostic tuple, not packet or editing
authority. In the
existing **100 prose paragraphs** Example, edit a paragraph and inspect Developer
diagnostics → timing → frame → planReuse. Hits describe inline search reuse; all
current geometry still comes from ordinary replay. Direct visual latency and source
preview latency are measured separately. Responsiveness targets remain unmet;
current product/integration acceptance is defined in STATUS and VALIDATION.

## Owned presentation reuse

The `owned-shell-v1` adapter retains one iframe realm and the current
native paint only. It stages a complete bounded publication off-document,
imports the entire packet as a **new generation** of the session's ABI14 reader, and checks
the ordinary native associations before adoption. Retiring a generation is terminal for it; a
publication's queries can name only its own generation. Source commitment and stale-paint retirement
remain in the parent ordered pump.

Paint identity includes every native paper/glyph element, order, viewport,
transform, exact metric/scale, face/glyph and logical length. Only SVG tuple v3's
page-relative line, cluster and logical-start indices are excluded from that key. They
remain exact current diagnostics in an independently owned side table. Current
resource namespace and complete outline bytes must also agree. Hashes, equal glyph
IDs, positional page numbers or matching text alone never certify reuse.

The frozen first/middle/end `Z` insertion witness (`editor_paint_differences.mjs`)
observes the same classification in all four hundred-prose variants: first changes
one page visually and eleven only in outline numbering/global diagnostics; middle
retains five exact pages, changes one visually and six only in diagnostics; end
retains eleven exact and changes one visually. This length-changing, page-stable
case does not imply that genuine reflow preserves later paint.

Only listener-free native paint survives adoption. Page associations, overlays,
event handlers, reader, targets and stops are fresh. The geometry adapter validates
replacement pages and rebinds its page/point index only at adoption. The editor's
publications paint glyphs as runs of exact records ([TEXT_DISPLAY](TEXT_DISPLAY.md#glyph-runs)),
each run one canvas layer in place of its `<g data-lines data-glyphs>` placeholder; the page's other
paint stays SVG. Exact page paint stays connected. When viewport, skeleton (every non-glyph
element and the runs' places), resource namespace and section suffix agree but a run's
glyphs change, the page and its layers stay connected: each changed run keeps its leading and
trailing glyphs that are equal in the same order, and at adoption clears and draws again
only the band the others covered or now cover (`litrynGlyphPlan`, `litrynGlyphApply`). A run
that grows past its canvas is placed again and drawn whole. Equality covers every paint
field and the exact outline path; the run-relative line, cluster and logical start are
diagnostics and do not count. A line's records are relative to its header, so a line is parsed
once by its text: a changed run parses only lines whose text it has not seen and adds each
line's header to its records, still checking every draw's outline and transform, which
`tests/native_paint_reuse.mjs` checks against a full parse. No
source correspondence, line fitting or native placement is inferred. Other cases replace the page section; its layers draw at once if the page it
replaces was near the viewport, otherwise when they come near. `reusedPages` counts complete
equal paint; `retainedRoots` and `reusedDraws` report the finer work separately. Current
section/viewport attributes and zoom are applied, and zoom draws visible layers again at the
shown scale. Old article listeners abort before new ones attach. Candidate cancellation
releases its reader and listeners without changing connected paint.

### Current metadata and resource binding

The additive manifest capability `nativePaintReuse: current-metadata-v1` and
installer `visualMetadata: 1` explicitly identify this adapter. The app requires
the matching capability.

Each draw's outline is the producer path `g<face * 2^32 + glyph>` in the publication's
checked resource namespace; a draw naming a face/glyph whose path is absent refuses the
publication. Complete path values are compared; a changed path is a changed paint. Canvas
layers hold `Path2D` values made from the current paths; no outline element is installed.

The bounded `litrynPreviewInstallation.diagnostic(publicationToken, page, drawIndex)`
returns one copied current `{outline, fields}` record (the draw's producer name and its
fifteen decimal fields), or null for an inactive/wrong publication or invalid index;
`outline(publicationToken, name)` returns that name's current path data; `glyphs(publicationToken)`
lists the glyphs painted now, Layers' hidden ones left out, with page, draw index, outline,
matrix and ink box. None grants navigation or source authority. They are replaced with the
current paint in the same synchronous adoption. Independent tests decode the complete
artifact's runs and compare every record, outline and draw order with them; they do not
normalize away current logical/cluster metadata or actual geometry.

One current side table and at most one candidate are bounded by the complete artifact's
admitted draw records and bytes. `diagnosticDraws` counts reachable current records; it is
not a byte or process-memory estimate. Old interaction and diagnostic queries retire even
while old paint is retained inertly. Closing the realm releases the layers, key set and side
table.

### Bounded installation sections

The normal update is a complete `native-sections-v2` envelope. HTTP headers bind
its document/revision/publication, exact uncompressed length and SHA256. The
frontend bounds the stream, verifies the destination, length and digest, then
converts only body and snapshot UTF-8. Snapshot JSON is parsed once, and admitted in two
parts: its head at staging (identities, story headers with their edit-target ranges, components
and calls), its stories' text, items, mappings, contexts and source when first asked (the
component inspector, source excerpts, the read-only transcript, test observation). A snapshot
that fails then refuses that inspection with its reason; editing, which reads the native reader,
is unaffected. The binary packet remains the transfer's unit views until import. The inert
snapshot DOM names the publication only (NATIVE_INSPECTION). Only UI and changed paint enter
DOMParser; executable shell code remains unchanged. Unexpected body markup refuses.
There is no base-relative assembly or per-chunk quota. The complete-equivalent
HTML and envelope both obey the original aggregate bound. Cold/full HTML remains
the independent reference route; full decoded packet import still executes.

The current/staged keys, section strings and diagnostic arrays fit the existing
one-current/one-candidate lifetime; each complete artifact remains independently
bounded under the unchanged aggregate rule. No additional publication archive is
introduced. Cold/full presentation remains the independent renderer. Timings expose
transfer, digest verification, UTF-8 decode, section/key/HTML preparation, packet
import and adoption separately, without cloning responses for telemetry.

Native input's optional abort signal removes publication-owned document/window,
EditContext and sink listeners on retirement. A new lifecycle closure is constructed
outside the staging function so it cannot retain the prior paint-key context. The
private root-adoption closure is cleared on retirement, including the initial
realm lifetime, so it cannot retain an earlier snapshot.
The parent serializes installation tasks and retires an obsolete installation's
authority at once. Its finite transfer is not aborted: the first obsolete transfer is
detached and drains (reported as `queue.draining`) while the newest installation
proceeds; it is never staged or adopted. A further obsolete transfer keeps the serial
owner until it settles, so at most two transfers exist, and the native host admits
the same two. Every transfer keeps its independent 15-second deadline. Staging checks
document/revision/publication again, then commits synchronously. No old page is
moved during staging. Failed import or association leaves the previous paint inert
and source/history available for same-revision Retry.

`LITRYN_PUBLICATION_UPDATE=full` selects complete-frame publication as an uncached
comparison. It uses identical native output, not different composition, and is not a stored
document preference.

## Selection contract

An optional generic optimizer selection enum admits classic (zero, the library
default) and fit-first. The source profile `fit-first` selects fit-first; `score-only`
selects classic. A document without a composition record composes as fit-first
(fit-first), start-aligned, without automatic hyphenation. Secondary demerits remain
line penalty 10, all other multipliers zero.

Fit-first compares the additive tuple (positive inline overflow, demerits,
automatic breaks, discretionary breaks, lines, existing predecessor tie).
Line overflow is max(0, final logical advance minus permitted target), in exact
Q31.32 units, after real spacing/expansion/tracking. Final/forced lines remain
ragged: available but unused shrink cannot reduce their overflow. Optical soft
lines use W+P_left+P_right. Totals use checked u64 addition. An exhausted numeric
range refuses atomically; no floating penalty or saturation represents overflow.

Roots and mandatory-segment summaries carry the objective. State dominance is
valid only for the existing equal future-state/prefix equivalence: adding the
same future nonnegative tuple preserves lexicographic order. Endpoint pruning
must compare overflow first, then score, strictly, after required policy work.
Selected replay independently checks final advances and each recorded overflow.
The default mode leaves the new objective fields zero and keeps old counters/ties.

A typed single-field edit changes only the proved Symbol. A composition preset writes one
literal record. Both use shared source/history.

## Within-preparation reuse

Optical certification must retain actual displayed cluster bytes, physical order,
suppression, positive stable natural metrics, script/font/origin facts and native
base-level evidence. Reuse existing original-range and prepared LEFT/RIGHT facts.
Unknown bidi, backtracking or withheld certificates take exact evaluation.
Ordinary final fitting remains authoritative and checks target, allowances and
mode. Certificate setup, queries and selected verification need separate counters.
The optional fitting intrinsic callback is implemented for the proved base-level,
nonbacktracking original/compact prepared cluster subset. Withholding a certificate
uses ordinary exact evaluation for that candidate; invalid payloads and selected
replay disagreement refuse atomically. The native product callback shares the fixed
Latin punctuation table with ordinary fitting. It does not infer Unicode from glyph
IDs. Tests compare v1/v2 exact/interactive targets, allowances and final geometry,
including partial/all withheld certificates, operational failure and corruption.
The glyph predicate is individual, not a cluster sum. Original cluster prefix
counts cover **all** candidate glyphs before suffix suppression; the retained
range independently selects physical optical edges. Prepared LEFT/RIGHT owners
retain an all-glyph nonbacktracking bit from their existing cluster scan. A negative
glyph with a nonnegative cluster sum withholds the candidate certificate and runs
ordinary evaluation, including errors on losing candidates. `fitting_glyph_visits`
is a native setup counter (not an application wire field). No extra allocation is needed.
The synthetic shape-safe one-scalar `a` with advances +20/-5 is admitted upstream.
On `a b. c d e f g` at measure 20, the old interactive path could publish while
exact evaluation refused the losing optical edge. The original/suppressed/LEFT/RIGHT
regressions now require identical atomic refusal in both selection modes, using
both an independent callback and the actual prose policy.

RIGHT prefixes may additionally reuse original indexed facts after an operation-local
identity proof. `litryn_compose_prefix_original` accepts only one original shaping
run/measurement fragment, exact complete ORIGINAL mapping, matching displayed bytes,
cluster boundaries, glyph IDs/advances/offsets, face/upem and base-level scalar order.
Reconstruction already copies the original run key; discretionary publication copies
that key from `original_run`. Changed metrics, generated/replacement/mixed mappings,
multiple fragments and a trailing space withhold this proof. Flags are not replaced:
the actual retained prefix and its suffix-splice evidence remain authoritative.
The proof caches only two booleans on that prefix owner, never source or edit authority.

An admitted prefix retains its real `logical_end` as the incoming LEFT splice floor.
Prepared destinations still require the independent bounded-floor certificate and a
strictly nonempty middle; direct joins, floor promotion and uncertified unsafe
destinations remain exact. Width and expansion visit prefix and middle separately, preserving fragment
rounding and ordinary callback order. Spacing, tracking and optical facts use the
proved original identities; selected ordinary replay still checks their adjustments.

Prepared LEFT internal spaces can reuse original unsuppressed capacities only when
all ordinary request fields match: complete original origin, exact logical boundary,
affinity, key/actual size, face, script, levels/directions, design advance and upem.
The original unsuppressed certificate must be present. A patch ending in a space or
containing a wider space cluster, changed/generated space or unproved mapping stays
exact. Index setup visits each patch cluster once; it does not scan source per edge.
`prefix_identity_queries/visits/reuses` and `patch_space_visits/patch_space_byte_visits` are native work
counters, deliberately not added to the application wire header.

Synthetic changed-metric, explicit-space, formatting, SHY and automatic-prefix tests
compare complete selected value fingerprints in both modes and sweep allocations.
The Auto real-font profile matrix compares tuples, fitting and ordinary replay with
expansion/tracking independently active. No future callback equivalence is inferred
from byte equality alone: the existing destination/floor certificates still apply.

### Outgoing reconstruction equivalence

The optional `reconstructed_spacing_intrinsic` contract admits operation-local
preparation of ordinary unsafe destinations. NULL preserves the old exact route;
the original-space callback is not implicitly broadened. The canonical owner is
the actual `litryn_line_reconstruct_result`, retained by the existing prefix owner.
Its LEFT/RIGHT ranges, glyphs, clusters, metrics and splice flags remain unchanged.
The existing optimizer callback contract requires identical results for equivalent
requests throughout one preparation; this does not memoize arbitrary effectful
callbacks or retain a font token across shaping attempts.

`litryn_line_reconstruct_can_reuse` reruns ordinary admission for the actual
line start and actual incoming floor, under the identical lower owner and callback
identities. Both must lie strictly before retained LEFT start; that start must also
be strictly above the canonical true/run floor. The successful canonical LEFT probe
therefore required concat certification rather than floor acceptance. All preceding
probes have starts at or above that final start and the same BOT/EOT flags. A retry
minimum can be clipped by the new floor only if its distance is below the next probe
width; with the new floor strictly below the final start, such clipping cannot change
any probe that the canonical run actually used. RIGHT requests depend only on the
unchanged destination and run. Different floors are retained and validated, not
normalized. Equal, overlapping, promoted/unproved, RTL or mixed-level cases stay exact.

The first indexed subset has LTR/base-level, one-scalar clusters and individual
nonnegative glyph advances. Measurement retains one fragment per reconstructed side.
Full LEFT metrics are kept for ordinary inspection; the retained advance is rounded
once from the retained design sum. Only a trailing ordinary-space suffix wholly
inside LEFT is certified. Explicit/internal/whole-LEFT suppression stays exact.
Changed 512-unit suppressed spaces are passed to the **new** callback with their
actual key, source-independent logical mapping, affinity and metrics. Suppressed
and unsuppressed success certificates remain distinct. Tracking/optical edges omit
the suffix, but the glyph nonbacktracking proof includes it; expansion uses the
retained fragment. No original 399/475 advance is substituted.

Each preparation and selected verification is charged as a materialization. Entries
are bounded by existing candidate admission and the retained allocator; each lookup
is attached to its candidate. Selected verification rebuilds the ordinary result
with the selected actual request and compares every patch, cluster and glyph field.
Ordinary final composition, spacing, expansion, tracking and fitting then replay and
verify the selected score facts. Operational failures remain atomic; certificates
promise successful ordinary behavior even on candidates that do not win.

`paragraph_optimizer_outgoing` compares complete selected fingerprints in both
selection modes across changed metrics, explicit spaces, formatting, SHY/Auto
chains, longer retry windows, bidi/signed fallbacks and withheld certificates.
The shaped suppressed-space failure is required in exact and interactive paths.
Every new owning allocation and each exact/one-short work allowance is swept. A
direct prepared-replay control changes backend metrics, injects a shaping error,
changes destination identity and moves the floor onto LEFT; all are refused or
fail verification with no retained allocation. The real Tinos test separately
proves multiple starts/floors while preserving its 399/475-to-512 counterexample.

Cold preparation remains a required control independently of native selected-plan
and browser paint reuse.
No old source mapping, page placement or interaction identity may be reused.

## Source scheduling and reader storage

An isolated source acknowledgement requests rendering in the next task. Further
acknowledgements within 64 ms use a 16-ms trailing window and a 64-ms non-extending
maximum timer. These timers make work eligible; the existing
pump still drains ordered source commands first and permits only one native request.
They do not bound an already-running render or authorize a browser draft. History,
visual commands and explicit Retry retain immediate scheduling. A bounded source
queue and one displayed publication/one candidate remain the owners; no render queue or
second native session is added. The shorter timer needs idle/burst/busy-render
application measurement, not a claim that the hundred-paragraph target follows.

A complete page's base64 packet is decoded through a native `atob` binary string instead of
recomputing base64 digits for each visited byte. Canonical alphabet and padding, and the decoded
size against the declared one, are checked before the packet array is allocated. Sections carry
the packet's bytes themselves (no encoding: a zero-run block encoding saved a quarter of the
bytes on a loopback transfer while costing the worker about 14 ms and the browser about 22 ms on
a 50-page keystroke that moved every later page). Successful import releases the parsed
snapshot's packet string;
the immutable snapshot remains available for detached inspection and byte oracles through
`litrynPreview.snapshot()` and the artifact itself. No packet or app wire field changes.

Candidate disposal explicitly retires its lifecycle, including failed/obsolete
loads. Cold/full-frame disposal also removes the iframe; persistent-shell staging
releases its detached candidate without replacing the realm. Geometry retirement frees the native reader owner
and drops its JavaScript engine reference. Inert SVG caret paint may remain, with
no query authority or retained engine through the geometry closure. Browser GC may
retain the now-unreachable Wasm backing store; retirement is not an RSS promise.
`litrynPreview.storage()` reports bounded byte counts and heap capacity only, with
no source offsets, handles or mutation operation. Independent memory tests sample
process PSS/RSS, browser heap/DOM counters where available, and displayed/candidate
owners during edits, cancellation, import failure, replacement and reopening.
Process/provider totals overlap allocator/JS/Wasm subsets and must not be added.
Measurements and release disposition are reported below and in VALIDATION.

The exact integer-ratio service first checks whether a*b fits in uint64. If so,
ordinary quotient and remainder equal the modular fallback by Euclidean division;
the product check precedes multiplication, invalid/aliased outputs still refuse,
and a one-limb product cannot produce an overflowing quotient for d>0. Wide
products retain the original 64-step implementation. This changes neither exact
rounding nor work admission, scoring, callback order or replay. Near-limb and
just-over-product-boundary oracles complement exhaustive small products.

SVG draw diagnostics use the explicit version-3 `data-draw` tuple documented in
`text_svg.h`: line, cluster and logical start are page-relative, so an unchanged
page keeps identical paint bytes when earlier text moves. All other integer fields
remain exact, in the same draw order, beside unchanged href and transform. No path, page, draw, coordinate
precision or inspection record is removed. One attribute replaces fourteen names
per glyph; this is serialization/DOM parse reduction, not an outline cache or
browser layout. Native/static/editor use the same painter. The independent
old/new decoder rejects malformed version/count/integer fields and compares
canonical draws plus exact decoded packet bytes under the same source/resources.
The tuple changes neither the app wire nor the inspection packet: the application queries the
native packet and never treats SVG diagnostics as interaction authority.

A sampled profile of twenty varied/tracking hundred-paragraph preparations found
cluster lower-bound searches and their callers among the remaining hot paths.
The interactive flow owner now builds a directory once, sized to the text: about one
bucket per four clusters, at least 256. A bucket
stores the first original cluster whose logical start reaches its threshold; the
last entry is the count sentinel. Queries still run the same binary lower-bound
comparison within that exact interval, a few clusters wide. Interior cluster bytes, gaps, duplicate
starts, EOF and out-of-range queries preserve their answers. No candidate is
pruned and no policy callback is bypassed. Setup visits are bounded by cluster
count plus bucket count and reported separately as `boundary_index_visits`; storage
is one size_t per bucket in the owner. Width queries whose boundaries were already found
(`litryn_flow_cluster_find`) pass the indexes on, checked without another search. Ordinary generic
flow creation leaves the directory disabled. The index has no revision/source
permission and dies with the preparation. Linear independent lookups and full
exact/interactive/replay oracles verify it, including multi-byte/bidi material.
