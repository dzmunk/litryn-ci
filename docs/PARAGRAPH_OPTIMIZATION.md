# Paragraph optimization

`litryn::paragraph_optimizer` is an optional private C17 service above hyphenation
and tracking. `LITRYN_BUILD_PARAGRAPH_OPTIMIZER` defaults OFF and requires both
HYPHENATION and TRACKING (which requires FONT_EXPANSION and JUSTIFICATION). Generic use needs no font files, HarfBuzz, dictionary
pack or new Unicode engine.

The request supplies a positive default Q31.32-inch measure, immutable linebreak and
hyphenation results from the same chain, the existing font/shaper/discretionary/
spacing callbacks, and explicit nonnegative scoring parameters. The result owns
selected line/score records and ordinary `litryn_line_compose_result` and
`litryn_justification_result` children, plus an ordinary `litryn_font_expansion_result`
when either expansion or tracking is enabled, and an ordinary `litryn_tracking_result`
when tracking is enabled. Tracking is destroyed before expansion, then justification.
With tracking alone the expansion child has NULL policy and identity geometry; with
neither policy there is no expansion/tracking child or corresponding search index. It borrows hyphenation and linebreak through
its lifetime. Source/CST may already have been destroyed. Destroying the optimizer
also destroys its children; their ordinary getters remain the downstream API.

An optional immutable `line_measures` prefix supplies positive measures by physical
line ordinal across the complete result, including forced/display-only continuation
lines. Beyond that prefix the default measure applies. Zero count preserves uniform
search. These are search inputs, not clipping widths applied after composition.
Variable-measure search retains distinct cumulative line counts at otherwise equal
states: they can face different future measures. It searches across mandatory
boundaries while forbidding edges that cross them, resetting adjacency/prefix state
there but retaining alternatives with different line counts. Uniform search keeps
its independent mandatory-segment traversal. The interactive path uses exact
traversal for a width prefix; it does not apply uniform-width index bounds. This
service does not choose frame membership or derive measures from line heights.

An optional `flow` request instead supplies finite positive-width/height regions,
a deterministic vertical-measure callback over each actually composed line, and
optional per-paragraph before/after spacing. It is mutually exclusive with a width
prefix. The exact search state retains both region and used
height, as well as line count and the existing fitness/prefix state. A candidate is
recomposed at each attempted region's real width before its height can establish
fit. Forced/display-only continuations consume their own region width and height.
All ordinary typography policies still run. Each new materialization consumes the
existing work allowance; see [certified vertical metrics](#certified-vertical-metrics)
for the interactive route that needs none per edge.

The first paragraph starts at the first region. Exact non-collapsing spacing consumes
capacity across regions; later paragraphs begin at the preceding selected flow end.
After the finite thread ends, the result retains a virtual overset suffix at the
last region's width, or the explicit default for an empty thread. It never discards
source or pretends an overflowing line was painted. The objective remains
paragraph-local, not a global minimization of story overset. Final ordinary replay
checks vertical metrics against selected facts. These are private composition
primitives; the editor uses this route for every story placed in frames.

Private finite-flow keep inputs may supply minimum physical line counts before
and after a paragraph split (0/1 unrestricted, maximum 8) and a keep-with-next chain.
The composer first uses its ordinary selected policy at the current start floor.
If the complete chain violates a painted finite-region constraint, the whole chain
advances monotonically and recomposes at the real new widths. A starting explicit
frame/page transition also restricts subsequent trial starts to matching boundaries.
Whole paragraphs inside one region are exempt; virtual overset is never painted.
This bounded policy does not redistribute an already selected line plan or promise
a global optimum over alternate paragraph placements. A constrained group that
cannot fit may become overset rather than weakening its declared constraints.

A table's rows (`litryn_paragraph_flow.cells`, LANGUAGE_12 §8) are keep groups of their own and
move as chains do; a row that opens its group and whose lines all went on past its region is placed
again from a floor at the region they reached, so every row's move is a floor. With header and
footer rows (`row_roles`) a body row continuing the table in another region starts below the
header rows' extent, and once the table has broken its body rows end the footer rows' extent above
their regions' ends: that extent is learnt when the table closes, and the table's keep group is
then placed again holding it back (`table_redo`, at most once more for a given extent). Repeated
rows that leave such a region no room, or header rows taller than a region at whose top they
stand, end the search with `LITRYN_PARAGRAPH_OPTIMIZER_TABLE_ROWS` at the table's first row.

Every proposal consumes the same cumulative search budget. Rejected value plans
and staged reuse entries are rolled back, while work and limit counters remain.
Warm runs still reject the same earlier proposals; reuse accelerates matching final
paragraphs without changing logical budget admission. Floors and actual incoming
flow are exact dependencies. The final result reports resolved floors for checked
placement. Native placement independently checks physical split minima and keep-chain boundaries
after replaying the resolved floors against real frame geometry. The native publisher supplies source-owned paragraph keeps through this interface;
the declaration controls and admission are documented in [LIVE_PUBLISHING](LIVE_PUBLISHING.md).

Greedy lineflow, composition and justification remain independently callable
library services with their existing selection/distribution behavior. They are not
a source policy: there is no `line-breaking` field, and every authored
paragraph-wide composition uses this optimizer (see
[EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md)).


## Equal-measure inline reuse during finite flow

The interactive finite-flow search retains its full ordered state traversal. For
one predecessor/destination pair, a single-line exact inline result can serve
another predecessor with equal reconstruction prefix and actual measure, even
when the physical cursor or preceding line count differs. Vertical policy runs
again at the actual cursor. The pair keeps its result at each of the last four
measures it was asked at, each holding a reference to its prefix, so beside a wrap,
where a pair's states stand at a few alternating measures, a line is composed once
a measure rather than once a state; another measure reevaluates the line, and the
pair's results go when the search moves to the next pair or a different prefix.
Two-line display-only continuations retain exact evaluation. The borrowed inline
view never survives the evaluator's next invocation; no page authority is reused.

The cold reference route materializes independently: the complete traversal keeps
no result past the state it was composed for. Bounded differential cases
compare complete breaks, geometry, flow and scores.

## Certified vertical metrics

An optional `flow.vertical_intrinsic` certifies a line's exact vertical extents without
a composition: the floor of the paragraph (fragment NULL, also an empty line's extents)
and each fragment's value. Certifying promises the ordinary callback returns their
componentwise maximum for every line of that paragraph at every measure. The values are
exact rather than bounds, because they decide which region a line fits.

Interactive search over unequal measures then uses the indexed edge facts at each
attempted region's measure and composes no line per pair. A paragraph whose runs resolve
to one value answers in constant time; a mixed paragraph answers from a range-maximum
table over its runs' certificates, built when the paragraph first searches (about
n log2 n values for n runs), in two reads, so a line's run count costs nothing beyond its
edge. Withheld certificates and two-line terminals compose
exactly, counted in `vertical_exact_edges`. Final replay still compares every selected
line with the ordinary callback; a false certificate refuses the whole build atomically.
The native adapter mirrors line geometry: strut and scaled font metrics per fragment,
all zero for a hanging marker.

An inline object's run (LANGUAGE_12 §5, maths' pieces and gaps among them) has no font's
extents: the request says so (`object`) and carries its box's (`object_extents`: its
height above the baseline and maths' depth below it, as composition rounds them into
`object_ascent` and `object_descent`); the native adapter certifies them as given, zero
for a hanging marker, as line geometry measures an object's fragment. A length
composition would refuse is left uncertified, so such a line is composed and refused there.

Beside a wrap a paragraph's search first runs in its window (the places where a line has
its region's measure and meets no wrap), its states merged there, and proves the result
holds or searches again in full, bounded by the window's best path. A relaxed search, every
state merged, runs first and bounds the window's search too: a state worse in overflow, or
equal in it and worse in score, than that real path is on no better path, since both only
grow along a path. Lines of many heights (inline objects) otherwise keep a state for each
place they reach, however many short lines got it there: a paragraph holding a formula of a
dozen terms beside a 1.2in square kept 22,669 states in its window, 285,446 edges in all;
bounded, 271 states and 7,686 edges, the same lines as the complete search.

From the region where every later measure, including the virtual suffix's, is equal, a
state's future no longer depends on its line count or cursor, because the objective is
paragraph-local. Those states merge by fitness, discretionary bit and RIGHT patch.
Before that region placement states remain, since lines can reach a different measure,
so this search is still quadratic in candidates times reachable placements.

`complete_traversal` is the control: no retirement, certificates or merging. The native
`reference_search` request runs it without allowance, for tests only.

## Authored line-oriented selection

The private `line_oriented` request chooses a separate deterministic composition
policy. From the current selected prefix it evaluates every legal next candidate
up to the next mandatory boundary using the same actual shaping, hyphenation,
spacing, expansion, tracking, optical fitting and native-height flow operations.
It commits the least-overflow/score candidate under the selected objective, then
continues from that fixed prefix without revisiting previous lines. Existing
secondary ties apply; exact ties retain the earlier candidate in source order.
A terminal display-only continuation belongs to its indivisible candidate pair.
Forced boundaries reset adjacency and transform-prefix state, not flow position.

This policy does not search a future suffix. A refused suffix remains an explicit
no-feasible-sequence result; it does not silently retry paragraph-wide search.
Work/allocator failures preserve the ordinary atomic-output contract. In a flow each
candidate line is measured as the paragraph search measures one (`flow_measure`): from the
index's facts at its place's measure, placed by certified vertical metrics, where both are
certified, and composed exactly otherwise; a flow holding such a paragraph builds the index's
vertical certificates even where its measures are uniform. A chosen line keeps its facts'
records, which final replay checks as it checks the paragraph search's. Outside a flow every
candidate is composed. The policy has a distinct selected-plan reuse identity. Composing every
candidate exactly, a 660-paragraph report of 72 candidates and 7 lines a paragraph spent its
67,418 materializations by its 16,920th candidate, a quarter of the way through its first
pass; through the index it takes none, and 190,000 edges a pass.
Finite flow may instead provide one explicit composer choice per input paragraph.
The vector is immutable and borrowed only during composition; missing or mismatched
inventories refuse before search. Each paragraph selects its algorithm without
changing the next paragraph's policy. Exact reuse includes that effective choice
and the actual incoming region/cursor. The caller's story choice remains the default
when no vector is supplied.

The independent finite fixture oracle enumerates complete ordinary plans and
compares their first different next-line decision rather than total paragraph
score. Those fixtures have feasible suffixes for admitted prefixes; they do not
claim that local and paragraph-wide policies produce the same result.

## Logical-start composition

The private `start_aligned` request uses the fit-first objective with no spacing,
expansion or tracking callbacks. Suppression and optical fitting still run; only
the logical starting edge enlarges the fitted measure (left for LTR, right for RTL).
No line stretches or shrinks. Overflow is ranked before demerits, as in justified
fit-first composition. A soft line's nonnegative shortfall uses its fitted measure
as the badness denominator; forced and paragraph-final underfull lines receive no
shortfall penalty. Overfull lines retain overflow and capped badness. The existing
line, discretionary and fitness penalties and deterministic ties still apply.
Both paragraph-wide and line-oriented selection use this rule. Final replay and
selected-plan reuse include the alignment, actual frame measures and all ordinary
resource/style inputs. The complete-path oracle scores shortfall independently;
real-font and logical-start optical fixtures check unchanged final advances.

## Owned selected-plan reuse

An explicit `request.reuse` optionally retains value-only selected paragraph plans.
Generic NULL callers and exact/reference search are unchanged. The store is not an
optimizer result: it owns key bytes, selected scalar records, expansion/tracking
line facts and logical admission costs. It retains no linebreak, shaping, itemization,
source, font token, prefix, prepared patch, composition or geometry pointer. The
cache allocator outlives the store; staged and retained vectors use that allocator.

This is only valid when the caller certifies deterministic callbacks across builds
with complete `reuse_identity` bytes. Mutable/effectful callbacks leave reuse NULL.
The native product adapter uses pinned immutable fonts/backend/resources and the
versioned pure prose policy. Current evaluation, itemization, shaping, linebreak,
Liang discovery and intrinsic indexing run before lookup. Provider/shaper failures
in those stages still propagate. No Lua result or source evaluation is memoized.

The exact key records the callback-environment bytes, default measure, variable-width
mode and remaining width suffix at this paragraph, selection/scoring,
paragraph text/kind/base direction, item kinds/suppression and contribution ranges
with resolved styles (family, language, size, weight, style, decoration), the composition, and
the automatic word/boundary candidates. The fonts' identity is in the environment bytes. Shaping,
bidi and script analysis, glyphs, clusters and legal opportunities are not keyed: they follow
from the paragraph's text and styles, the fonts and the policy (a paragraph is its runs' whole
shaping context), and the candidates record what discovery produced. Keying them as well cost
about 52 bytes per glyph.
Integer fields are appended separately, in a fixed order, as self-delimiting unsigned
LEB128 values, so equal key bytes mean equal values; C padding and pool offsets are
not keys.
`tests/editor_reuse_oracle.mjs` (`litryn.editor_reuse_oracle`) is the oracle for any change to
the key: the same open and edits with plan reuse off and on must give byte-identical body and
packet sections, and one edit replaces a letter without moving any break, which only a key that
holds the paragraph's text tells apart.
Positions and array references are paragraph/run relative. Hash equality only
selects a comparison: complete key bytes must also match. No paragraph ordinal,
source handle, source offset, occurrence permission or publication is cached as
identity. Those values are deliberately reacquired by ordinary current-owner replay.

In uniform flow (every region and the virtual suffix one measure, the interactive fast
index, a paragraph composed paragraph-wide), the uniform search selects breaks without the
cursor, so the key names the one measure, the paragraph's transition, start floor, spacing
and environment words, but not the incoming cursor or the regions' heights. Each entry also
keeps, exactly, its placement's inputs: the incoming region/used-height cursor, the region
count and the remaining regions' widths, heights and starts. Equal ones restore the
outgoing cursor and every line's placement as before. A paragraph whose kept placement stayed
inside its start region, with no break before it, no start floor that moves it, both starts
region tops or neither (a top drops the before-space), and its whole extent (spacing included)
ending strictly inside a region of the same width and height from the current cursor too, is
restored moved: each line by the difference of the two starts, the
outgoing cursor likewise (`shifts` in `paragraph_reuse.c`). Every placement decision compares a
used height with its region's (spacing cut at a region's end, a full region skipped, a line
that does not fit), so from both starts each decision is to stay, and the breaks' vertical metrics do not
depend on the cursor. Otherwise the stored breaks become the forced path (candidate indices and
selected lines) that the exact flow placement reproduces exactly as after the uniform search,
which is skipped and charged as it was used; the existing check that the placed plan equals the
forced plan holds by construction. So a paragraph that gains a line leaves every later
paragraph's plan reusable: moved, and placed again only where a region boundary falls inside it
(at 50 pages 37 of 218 later paragraphs, composition on such an edit 18-21 to 7-15 ms; the
opening's final pass places 132 fewer).
Elsewhere finite-flow keys include the incoming region/used-height cursor, region count and
exact remaining widths/heights (including the virtual suffix's width), paragraph spacing,
and optional exact per-paragraph environment words, and a changed earlier paragraph
invalidates successors until both their inputs and incoming flow state converge exactly.
The native frame producer supplies resolved strut above/below values; the global
identity still certifies font/metric and policy behavior.
The callback receives the current composition on ordinary replay, which verifies
selected vertical facts. No owner pointer or page editing permission is retained.

Within that pure contract the exact same ordered candidate graph, legal transforms,
metrics, capacities, objective and deterministic ties have the same selected path.
All mandatory segments are retained in that path. An unchanged input's previously
successful losing candidates cannot acquire new operational policy failures under
this contract; arbitrary callbacks cannot claim it merely by returning equal text.
A stored line's `source_index` is a paragraph-candidate ordinal, translated to the
current native opportunity/candidate on lookup. Selected logical boundaries and
word positions are restored against the current paragraph. No old source range or
page coordinate enters that conversion.

Ordinary plan composition reconstructs LEFT/RIGHT from current owners and runs the
normal spacing, expansion, tracking and fitting callbacks. Selected natural/effective/
final advances, suppression, capacities, residuals, allowances, origins and overflow
are checked by the existing optimizer replay. Cached lines do not masquerade as
fresh intrinsic certificates. Geometry, pagination, mapping capture and every native
edit target/stop are rebuilt, including later pages moved by an earlier edit. Width
changes miss. Uniform pagination can reuse inline plans after height changes;
finite-flow search also keys height and incoming vertical state because these can
change the available line widths and selected breaks.
Font-owner replacement drops the session store; policy/capacity/language/style/face
changes are exact-key misses. New/Open destroys the live session and its store.
A source error publishes no geometry; recovery still evaluates current input before
any lookup. Supplier changes never reuse permission, even when inline values match.

A live session keeps one store per story and per pass. Continuing-flow sizing
composes against the capacity graph and the final pass against the resolved graph.
A paragraph that is not position-free keys its region inventory, which differs
between the two, so one shared store would let each pass replace the other's
generation. The two stores are partners (`litryn_paragraph_reuse_partner`): a miss
in a pass's own last generation probes the other's, read-only, and saves only to its
own. A position-free paragraph's key has no region inventory, so the opening's final
pass replays every plan the sizing pass searched instead of searching the document a
second time. A plan found in the partner keeps its identity (the two stores have
disjoint identity ranges). The search counters a sized composition reports (optimizer states,
edges, certified and exact edges, and the fitting and prepared-boundary details the Typography
usage shows) add the sizing passes' work to the final pass's, so an opening reports the search
its replayed plans came from rather than a replay that searched nothing; a paragraph that is not
position-free is searched in both passes and counted in each (`opening_reports_its_search`). An
edit that composes once at the last page counts reports its own search. Both stores of a story share its lifecycle (story
removal, font-owner replacement, reuse off, New/Open). `tests/editor_flow_plan_reuse.mjs`
requires all 86 of the 14-page report's paragraphs to hit on the opening's final pass,
85 after a one-letter edit, an added line or their Undo, and packet, SVG, layout facts and search
admission equal to reuse off.

With footnotes (LANGUAGE_12 §8) the breaks are still the measure's, so a footnoted paragraph in a
uniform flow is position-free: its key holds its content and measure, a body's the notes' measure,
and its placement key adds what places its notes, the area and carry it starts with, the carried
lines' heights, and its own notes' mark offsets and line heights. A plan placed elsewhere replays
there through the exact placement, notes and all; one is kept in place only when that whole
placement is equal, and never shifted. Under span bands a band closes at the notes placed in its
columns, which the cursor does not hold, so a footnoted paragraph there keys its cursor. The bodies,
first composed alone, take and give plans through a scratch store whose entries start at their
first paragraph, each body from the virtual suffix's top, keyed as when they are composed again
in order: an edit outside the notes composes no body, one inside a note composes that body twice
(alone and in order). A note added or deleted numbers the later marks again, and their paragraphs
compose again. `footnote_areas` (optimizer: warm plans, the misses of an edit outside and inside a
note, every allocation failure through a warm store) and `footnoted_pages_follow_edits` (session)
hold this to cold.

One previous successful search and one replacement generation are kept. The default store has no
entry, line or key-byte bound (ROADMAP D11): a fixed bound saturated, and every later paragraph then
searched again on each keystroke (a 440-page story's 15,800 lines exceeded the former 16,384-entry
and 32 MiB bounds). A store may still carry explicit bounds
(`litryn_paragraph_reuse_create_bounded`), and its replacement generation inherits them. Vector capacity and growth overlap
are charged to the caller allocator inside its existing quota. Key saturation stops
further key generation; unsupported oversized stores use uncached search. Exact
comparison has no byte cap of its own (ROADMAP D11). Sealing a store indexes its ready entries by
key hash (open addressing, at least twice as many slots as entries), and lookup probes that index
(equal keys are equal inputs, so the order cannot change what is reused): constant expected work
per paragraph, with no probe ceiling after which later paragraphs would stop reusing.
There is no historical document or VM per entry and no process-global cache. Search
failure destroys staging and preserves the prior valid store. Downstream failure
may retain a valid value-only search result but never interaction authority.

The original cumulative search allowances remain logical admission. On a hit,
collection is still performed; avoided state/edge/materialization and selected
reconstruction-verification costs are reserved from the same document allowance.
Warmth cannot make a cold search-budget refusal pass. Physical counters retain their
old meaning; separate reuse counters expose avoided logical work and key/comparison
bytes. The ordinary final replay runs on every hit unless the store retains a composition
holding the same plan: each store keeps the composition of its last successful search (one per
story, shared with its partner), with each paragraph's plan identity, and a paragraph whose plan
identity it holds copies that paragraph's lines, runs, clusters, glyphs, mappings, bidi runs,
visual order and bytes, every index rebased and its offsets moved (`litryn_line_compose_reuse`);
its lines must match the plan's in count, extent, end and measure, or the build refuses. The
reuse identity's promise that the callbacks are deterministic is what makes the copy the replay's
result; composing without the store still meets every callback. Allocation failure propagates
without partial output; no silent greedy fallback or per-paragraph budget reset.

The product's diagnostic `planReuse` tuple is additive HTML metadata, version 1:
`[version, hits, misses, keyBytes, comparisonBytes, probes, candidates, states, edges,
materializations]`. The last four fields are avoided logical costs (collected
candidates remain physical). It carries no source or edit authority and adds no wire, packet or ABI field. `LITRYN_NATIVE_PLAN_REUSE=off` selects the identical
uncached worker pipeline for correctness/performance controls; only `on`/`off` are
admitted. The editor manifest names `selected-plan-v1` and diagnostics remain bound
to the activated publication.

## Caller-owned search admission

The optional `request.work_budget` points to a caller-owned remaining allowance
for CANDIDATES, STATES, EDGES and MATERIALIZATIONS. Initialize `exhausted` to
`LITRYN_PARAGRAPH_WORK_COUNT` (none). NULL preserves the existing unbudgeted
service and all ordinary result/work projections. Zero is a real limit;
`SIZE_MAX` is a finite allowance, never an unlimited sentinel.

Both entries charge before entering the corresponding work:

- One candidate unit before collecting each base/automatic opportunity.
- One state unit before retaining/appending a new state, including every mandatory
  segment's root. Merging/replacing an existing state consumes no additional unit.
- One edge unit before inspecting each predecessor/destination pair, including
  cached, refused and score-bound-pruned edges. Safe allocation-free edges count.
  Each width retirement charges one more; a retired group's later pairs are not
  inspected and are counted in `width_skipped_edges`.
- One materialization unit before each exact candidate evaluation or canonical
  discretionary preparation attempt, including an uncertified/unavailable attempt.
  Final selected replay is separate; its records are bounded by admitted states.

Allowance consumption is cumulative across Paragraphs and may be shared across
sequential calls by the same caller. On exhaustion, the denied counter remains zero,
`exhausted` identifies it, and build returns `LITRYN_ERROR_LIMIT`. The caller's
report is untouched and staging is destroyed; no partial or greedy result is
published. Consumption survives every failure, including allocation/callback
failure after admission. The caller must explicitly replenish/reset for Retry
and must not mutate/share the budget concurrently or from callbacks. No budget
pointer survives in the result.

These are search-unit limits, not a wall-clock deadline or a byte-visit quota.
Input indexing, equality comparisons, selected replay and arbitrary callbacks
still need independent input/resource/allocator bounds. Materialization consumption
can exceed `work.materialized_edges` because canonical preparation is charged too;
ordinary counters retain their established meanings. The editor's allowance is
`litryn_text_layout_search_budget_init`; a publication shares it across stories.

## Selected plans and exact candidate lines

`line_plan.h` is a private value-only plan: Paragraph, physical logical start,
visible end, consumed boundary, end reason and exact break source/index. Base
records refer to the original linebreak array. Automatic records refer to the
borrowed hyphenation array and retain whole-word range facts. Required terminal
empty/display-only lines have an explicit continuation record sharing the terminal
base opportunity. Each record may carry a positive physical measure; zero uses the
replay request default and negative values refuse. Continuations have their own
measure. Plans contain no glyph pointers or font tokens.

`litryn_line_compose_build_plan` replays a complete authorized plan into the normal
composition representation. It verifies logical continuity, exact base indices,
end reasons, terminal continuation records and mandatory barriers. Automatic
records are authorized by the optimizer against its supplied hyphenation result;
they are not fabricated UAX opportunities.

The composition-owned private evaluator uses the same fragment copying, patch
chaining, Q31.32 measurement and logical per-line bidi machinery as final replay.
One candidate line may reuse shaping, reconstruct an unsafe edge, or apply a
caller discretionary transform. No estimated hyphen width or separate glyph model
exists. Incoming RIGHT patches override original shaping and remain atomic through
their certified suffix. New LEFT transforms respect that splice floor without
turning the floor into BOT. Patch-to-patch joins require the existing two-sided
concat proof. Forced separator bytes stay outside visible display text.

Discretionary policy requests distinguish authored SOFT_HYPHEN (a real nonempty
trigger range which LEFT must consume) and AUTOMATIC_HYPHENATION (a zero-length
anchor with validated whole-word context). Automatic transforms can insert a mark,
change spelling on either side, or emit no mark. The generic service chooses no
hyphen character and inserts no logical SHY. Its automatic mechanism is private to
the composition engine; the standalone SHY entry remains tied to a real handoff.

Shared justification analysis accepts a transient composition view. Space
classification, complete measurement-fragment suffix suppression, capacities and
rounding are identical to ordinary final justification. A spacing-policy request
carries linebreak authority, logical Paragraph/line range and a line-local cluster
index, rather than a persistent composition pointer or provisional global index.
It also carries the existing complete mapping/run/font/metric facts.

During one operation all callbacks must return equivalent values for equivalent
requests. Interchangeable font tokens may differ; face identities, glyph values,
transforms and spacing capacities must not. Candidate scratch views expire at the
next evaluation. Callback arrays/tokens are copied or consumed synchronously.

## Expansion-aware fit and replay

`expansion_policy` / `expansion_user` enable the same intrinsic geometry policy as
standalone fixed-line expansion. No policy means no expansion index, records or child
allocation; the pre-expansion value projection and search counters remain unchanged.
Only nonempty soft lines have expansion fragments. Final/forced lines retain their
existing ragged scoring, including shrink-based overfull badness, with zero expansion.

For required adjustment magnitude R, matching word-space capacity S and expansion
capacity E:

```text
space_applied = min(R, S)
remaining = R - space_applied
expansion_applied = min(remaining, E)
post_residual = remaining - expansion_applied
fit_capacity = S                 if R <= S
               S + E             otherwise
badness = existing_cubic(R, fit_capacity)
fitness = existing_thresholds(R, fit_capacity)
expansion_badness = existing_cubic(expansion_applied, E)  # zero if unused
expansion_demerits = expansion_badness * font_expansion_badness_demerits
```

Signed applied/residual values follow stretch/contraction. The checked expansion
component is added to line demerits; all prior penalties and tie ordering are unchanged.
Capacity remains a hard applied limit. Enabling unused capacity cannot improve fit.
No float, saturation, per-glyph rounding or spacing/expansion tradeoff is introduced.

`font_expansion_internal` owns effective-fragment discovery, policy validity and ppm
conversion. Exact candidates use its allocation-free visitor over transient composition
and spacing views. Invalid expansion limits make that edge unusable; alternate complete
paths continue. Operational policy/overflow errors are fatal, including losing candidates.
Required policy inspection precedes the existing endpoint score bound.

Interactive lines preserve `[RIGHT] + original middle + [LEFT]` grouping. The flow
fragment visitor queries signed indexed cluster sums and scales each partial original
run once, excluding the same suppressed suffix as spacing. Prepared patch runs cache
signed sums, exact widths and unioned mapping-origin masks once on explicit expansion
setup; no expansion cache allocation occurs when disabled. Patch fragments remain
separate even when their font identity matches the original middle. Their ordinary
expansion policy is called per query; only geometry is cached.

`options.expansion_intrinsic` can certify exact valid adjustable/ppm limits for every
ORIGINAL slice of one shaping identity, independent of width/design sum. Its request
contains no slice width or publication index. Setup calls it once per original run.
Withheld certification uses ordinary per-slice policy inspection, still without a
candidate line artifact. Successful valid ordinary-policy behavior is part of the
certificate; errors may never be hidden. Final selected ORIGINAL opportunities compare
adjustability and both ppm limits individually, even when rounded capacities coincide.
Patch opportunities never require intrinsic support.

Composition stores `shaping_direction` before per-line L1 subdivision. Every final
run belonging to one measurement fragment retains the same shaping identity, even
when final `direction` changes. Expansion policy authority contains no line/fragment/
cluster publication ordinals, so transient and selected fragment requests agree.

Selected expansion facts are exposed separately as `expansion_lines`: stretch, shrink,
signed applied amount, post residual, expansion badness and demerits. NULL policy
publishes NULL/count-zero and no expansion child. Final ordinary composition and spacing
replay is followed by ordinary fixed-line expansion and equality checks on all scored
capacities/applied/residual values. Distribution and reduced rational scales belong
exclusively to that child service. A violated selected certificate or replay mismatch
returns INVALID_ARGUMENT with report atomicity; it never triggers reoptimization.

The exact optimizer and independent exhaustive path oracle remain permanent. Compact
search can still visit O(C²) candidate pairs and O(fragments per pair) geometry facts.
No linear-complexity or approximate path selection claim is made.

## Dynamic program and state equality

Candidates merge base opportunities and automatic candidates in increasing logical
order. Hyphenation has already suppressed base collisions. Mandatory boundaries
partition independently optimized segments; no edge crosses a separator. Each
segment starts with DECENT fitness, no preceding discretionary, and no active
patch. Scores and selected records accumulate into one coherent Paragraph result.

Each destination considers all earlier surviving states. State includes predecessor,
fitness, preceding-discretionary bit, cumulative score, automatic/discretionary/line
counts, and the owned future RIGHT patch. Candidate semantic refusal discards that
edge while alternatives remain available. Operational callback/allocation/overflow
errors abort the entire operation. If an endpoint has no viable state, the semantic
outcome is `NO_FEASIBLE_BREAK_SEQUENCE`, with no partial result or greedy fallback.

At one destination, states merge only for equal fitness, discretionary bit and
exact future RIGHT-patch values. Safe states have no patch and compact to at most
four fitness states per boundary. Patch equality compares normalized owned values:
logical extent, display bytes/mappings, run keys/face/levels/capabilities, glyphs,
clusters, width and splice certificates. No pointer or hash alone proves equality.
A policy depending on the predecessor line start can produce different states at
the same boundary; those states are retained.

Equal-score paths prefer fewer automatic breaks, fewer discretionary breaks, fewer
physical lines, the earlier flow cursor, then the earlier predecessor state. Candidate
traversal is logical and deterministic. Replacing a dominated destination state happens
before that destination is used as a predecessor.

Where a route may leave edges uninspected (fit-first without adjustment or optical
environments, and all flow search) a finished destination's states are put in value
order: fitness, discretionary bit, line count, cursor, then admission. "Earlier
predecessor" therefore means earlier candidate, then this order, in every route, so
selection does not depend on which edge first reached a state. Other environments never
skip edges and keep admission order.

Safe candidate assembly invokes no font, shaping or discretionary callbacks.
Spacing callbacks remain necessary for exact capacities. Equivalent incoming prefix
states at one source/destination pair reuse candidate facts.

## Width retirement

Interactive fit-first search with one measure and no expansion, tracking or optical
fitting retires a predecessor group once an edge from it to a shape-safe soft base
break overflows. Overflow ranks first, adds across lines and is independent of
adjustment history. So take any later destination d and a path using that group's line
to d: splitting it at the break m keeps the prefix, suffix and future state, replaces
one overflow c(i,d)-T by c(i,m)-T plus at most c(m,d)-T, and is strictly smaller
because the parts' compressed widths sum to at most c(i,d) and T is positive. No path
through a retired edge can be selected, so neither signed advances nor capacities need a
monotonicity assumption; the inequality is what is checked:

- At m: the edge is indexed and overfull for every state in the group, and m's suppressed
  spaces do not shrink below zero, so the joined line holds the parts.
- At every d: the still-active midpoint's own edge discharges the exchange. An indexed
  edge must be refused by certificate (the longer line is too) or have compressed width
  of at least 4 layout units, above the rounding of joining measured ranges. A line
  starting inside a certified LEFT patch is composed exactly, because that start lacks
  splice context, yet each retired start precedes the patch and reuses it. Its line must
  fit and the patch must be strictly wider than the midpoint's tail it replaces.
- Otherwise, as for an uncertified policy, the segment restarts with complete traversal.
  A restart keeps consumed allowance and prepared boundaries; it never resets a quota.

A first indent (LANGUAGE_12 §4) keeps this route: only the line from the paragraph's start,
the root group's, has its own measure T1 (the uniform measure less the indent and the signed
first indent), and every other line has T. The retired group's lines to m and to d start at one
byte and share a measure, the split's second part takes T > 0, and no extra line moves a later
line to another measure, so the inequality holds unchanged. Each edge's facts, its fit and its
discharge target its own group's measure; a paragraph whose first indent leaves either measure
at the margin or below keeps complete traversal. The paragraph's breaks still depend on its
measure alone, so its plan stays position-free in a uniform story.

A first-line style (LANGUAGE_12 §4) forces its paragraph's first break instead
(`litryn_paragraph_flow.first_line_ends`): the edge from the paragraph's start goes to that
candidate alone, overfull or not, and every later line is searched as usual. Text layout chooses
the break before the search, in two shapings. The first styles the paragraph's whole first
segment (to its first hard break), a probe; `litryn_paragraph_optimizer_first_lines` evaluates
each word end in order with the search's own edge evaluation at the first measure, scored
fit-first, and takes the last whose line has no overflow (the first when none fits). Fit is not
monotone in the break: a hyphen wider than a word's rest, a last letter's protrusion and
negative tracking give width back at a line's end, so the scan goes past every fitting candidate
until two word ends in a row overflow. Automatic hyphenation breaks never end a first line: the
prose policy hyphenates within one face, and the face the word's rest takes after the first line
is not in the probe; an authored discretionary break does. The second shaping styles the text to that break and patches the
probe; shaping signs what chooses the break (the measure, the paragraph's indents, its
composition and the reuse identity), so an unchanged paragraph keeps its break and shaping with
no probe. Such a paragraph is placed by the exact search through the index, like a drop cap's,
and is not position-free; the story's other paragraphs keep the uniform route. Where the
regions' measures differ (columns can differ by a layout unit's rounding), the break is chosen at
the narrowest, as split's lanes and span's regions are measured, so the line fits wherever the
paragraph lands.
`tests/test_paragraph_optimizer.c` (`first_line_breaks`) forces every word end in turn over many
widths and checks the chosen one is the last without overflow.

Contract change: an operational failure or checked-arithmetic overflow that only an
uninspected, provably losing edge could raise is no longer observed there. Any input the
reference route composes selects identical lines, and required policy inspection still
precedes every inspected edge. Score-only demerits can prefer one overfull line, so
they keep complete traversal. Unequal measures do too, because an extra line can move
later lines to a narrower measure.

`tests/paragraph_optimizer_capacity_cases.h` compares this route, the reference build and
complete traversal over a seeded corpus (widths, unequal measures, indents, hyphenation,
keeps, justified and start, fit-first and score-only), with the exhaustive oracle and warm
reuse where applicable. `tests/flow_capacity.mjs` requires equal painted bytes on real fonts.

For safe prose there are O(C) retained states and O(C²) candidate materializations,
where C is candidate count. Each materialization traverses its actual line material;
with bounded word lengths aggregate work can be O(C³). This is an exact reference
optimizer, not a linear-time interactive algorithm. Transformed states can grow
further when policies produce distinct future patch values; no unsound merging or
arbitrary truncation hides that cost. Counters expose states, merges, edges,
materializations, refusals, callbacks and peak retained states. The 1024-word witness
has 4,083 states and 524,800 materialized edges; it has no shaping/font callbacks.

## Interactive safe-edge engine

`litryn_paragraph_optimizer_build` remains the exact reference algorithm.
`litryn_paragraph_optimizer_build_interactive` uses the same request/result and adds
an optional intrinsic spacing callback/context. The two traversals share immutable
candidate topology, scoring/tie arithmetic, state value equality and final publication;
the exact traversal and independent exhaustive small oracle remain regression controls.
The interactive traversal maintains explicit predecessor groups per mandatory segment.

A fast edge must select a shape-safe base opportunity, not SHY, with no incoming
RIGHT patch and original cluster-aligned endpoints. The initial conservative bidi
certificate requires one stored scalar per cluster throughout the range. Wider
clusters use exact evaluation, since a final L1/L2 boundary might cut them. For
intrinsic capacities, spaces whose original level differs from the Paragraph base
also use exact evaluation: L1 could change a callback-visible fact. A tab's advance
depends on where its line starts, so a line holding one is composed. These restrictions
are proofs of eligibility, not changes to candidate topology or admissible paths.

An inline object (LANGUAGE_12 §5) is indexed as its box. Its width is the line index's
unit for its run (`object_width`, or a maths piece's rounded span), the advance
composition gives it; it is no word space, so the spacing policy gives it no capacity,
and it takes no glyph scaling: its run's expansion
certificate is a certified zero limit, which final replay checks against the ordinary
analysis, which asks no policy for it. Its height is its run's vertical certificate
([certified vertical metrics](#certified-vertical-metrics)). A space between two pieces of
inline maths (`math_gap`) is discarded by a soft break after it, as composition and
justification discard it: the index takes it as the line's suppressed suffix, apart from
ordinary spaces. A maths cluster holding stretchable spaces (`litryn_math_glue`) is, in
a justified paragraph, a capacity of its own at its cluster, TeX's
(`litryn_math_glue_capacity` at its run's size), as justification makes it an opportunity
of kind `LITRYN_SPACING_MATH_GLUE`, beside, never among, word spaces; a discarded gap's
goes with the suffix, as justification suppresses it. Replay checks each selected
opportunity's capacity, maths' included, against the index's.

The interactive flow owner also retains a directory for original cluster lower-bound
queries, about one bucket per four clusters (at least 256), so a 1,000-page story
searches a few clusters per query rather than a 256th of the document. It narrows the
same binary search to an exact logical start interval; no policy callback, source
authority or candidate is skipped. Storage is one size_t per bucket in the owner,
freed with preparation. Setup comparison visits are bounded by cluster count plus the
bucket count and exposed as
`boundary_index_visits` in native statistics; generic flow creation leaves the
optional directory disabled. Independent linear lookup and exact/replay tests cover
empty/multibyte/bidi input, gaps, EOF and out-of-range queries. This is local immutable
indexing, not cross-revision paragraph caching or a new application wire field.

The private `litryn_flow_measure_range` query uses the existing indexed signed
run-fragment design sums and ties-even Q31.32 scaling. It copies no display/glyph data,
allocates nothing and runs no bidi. A cluster index stores the maximal ordinary
U+0020 suffix; measuring the retained prefix reproduces complete-fragment suppression,
including signed/backtracking advances and size/font boundaries. Explicit spaces,
NBSP and wider clusters never become ordinary suffix spaces by inference.

`litryn_spacing_intrinsic_policy_fn` inspects only fast-indexed ORIGINAL spaces,
using immutable lower authority and space/logical/font/script/level/direction/metric
facts. It has no line identity or local ordinal. Its result is an independent pair
of certificates:

- `unsuppressed_valid`: for every candidate where this original space is internal
  or otherwise unsuppressed, ordinary policy succeeds and returns the same valid
  `capacity`, independent of candidate identity. If false, capacity must be all zero.
- `suppressed_valid`: for every candidate where this ordinary space belongs to the
  suppressed trailing suffix, ordinary policy succeeds and returns valid data.
  Numerical suppressed capacity is irrelevant, since it is never applied.

Neither certificate is inferred from the other. A line-dependent ordinary policy
must withhold the relevant certificate. Prefix counts locate uncertified internal
spaces and uncertified suppressed suffix spaces without scanning each line; an
affected edge uses exact evaluation while other eligible edges remain fast. Explicit
spaces are never suppressed. NULL ordinary policy has no callbacks or policy refusals,
so zero-capacity fast evaluation needs no intrinsic callback. A non-NULL policy with
no intrinsic callback uses whole-request exact fallback.

Each eligible original space is indexed once; checked capacity/certificate prefixes
reset at mandatory/Paragraph barriers. No candidate opportunity array is built. Per-
Paragraph mode reports FAST, MIXED_FAST_EXACT or EXACT_FALLBACK (the reference entry
reports EXACT_REFERENCE). Counters distinguish index calls, state certificates,
uncertified-edge fallbacks, fact queries and full materializations.

Unsafe, active-patch and uncertified edges use the shared exact composer and ordinary
spacing analyzer. Authored/automatic edges may use the certified preparation path below. The intrinsic callback is never
required to understand generated INSERTION/REPLACEMENT spaces or changed metrics on
selected exact fragments. No intrinsic replay callback exists for those fragments.
Their scoring and final replay already use authoritative ordinary policy.

Final plans always use normal composition/bidi and justification. Replay verifies
aggregate score facts and each unsuppressed original space on a selected fast line
against its cached capacity, including adjustability. Equal totals cannot conceal
swapped individual capacities. Ordinary final justification calls and validates the
policy for selected suppressed spaces, providing concrete verification of their
certificate; no numerical equality with intrinsic capacity is required. For unselected
fast candidates, the explicit certificates authorize omitting those ordinary calls.

Malformed certificates produce INVALID_INTRINSIC_POLICY with no result. Ordinary
INVALID_POLICY makes an exactly evaluated candidate unusable; alternate paths remain
available. Operational errors from either callback are fatal and preserve the caller
report. Claiming certification without satisfying its guarantee violates the callback
contract; selected fast capacity mismatches return operational INVALID_ARGUMENT rather
than publishing different scores.

Score-only and unequal-measure search retire no predecessor merely because minimum width
exceeds the measure: overfull edges are still legal and badness is capped, so even positive
monotone width cannot establish score dominance. Signed advances and suffix suppression add
further obstacles. [Width retirement](#width-retirement) states the fit-first exception.
Transformed endpoints retain all relevant predecessors. At a mandatory segment endpoint, the first feasible
complete path supplies a score bound. A predecessor with strictly greater cumulative
score can skip further scoring because all additions are nonnegative. Required
ordinary-policy edge evaluation still happens first: even a losing candidate can
produce an operational failure. Equal-score states remain, preserving every tie rule.
Earlier destinations are not pruned, which
also preserves reference state-creation ordering.

Safe prose retains O(C²) lightweight candidate queries (O(log N) range endpoint
lookup), O(N) cluster/space indexing and O(C) compact safe states. It eliminates
O(C²) transient artifacts and their approximately O(C³) material traversal. There
is no per-safe-query allocation, copying or bidi. Counters distinguish fact queries
from full materializations, intrinsic calls, bound pruning and final replay.
Difficult Liang edges still require exact transformed evaluation; there is no
width approximation, beam search or claim of linear overall optimization.

## Certified discretionary preparation

`litryn_paragraph_optimizer_build_interactive(allocator, request, options, report)`
accepts optional `litryn_paragraph_interactive_options`. Its independent callback/context
pairs are `spacing_intrinsic` and `discretionary_intrinsic`; NULL options certify nothing.
The private value-only `discretionary_certificate.h` defines candidate-invariant facts
and three results: UNCERTIFIED, CERTIFIED_UNAVAILABLE and CERTIFIED_TRANSFORM. It exposes
Paragraph/boundary/trigger/word identity, immutable logical text, adjacent runs and
languages, never physical start, floor or incoming prefix. No language-specific mark
is built into the engine.

A certified transform promises ordinary-policy success, availability and identical
logical ranges/display bytes for every covered compatible no-prefix request in the
mandatory segment. Unavailability promises successful `available=false`; its strict
applicability bound is `line_start < trigger_start`, since there is no shaped LEFT
splice. Uncertified candidates remain exact. Returned transform bytes are copied
immediately, before resolver/shaper callbacks. Invalid certificate enum values are
operational INVALID_ARGUMENT; operational certificate errors are fatal. Malformed
transform ranges or bytes receive the same semantic validation as ordinary transforms
and cause exact per-edge fallback after canonical refusal.

Composition owns each opaque operation-local prepared boundary. At most one canonical
preparation is attempted per reached certified candidate, using segment start and no
incoming prefix. It shares all ordinary discretionary transform/EGC/font/shaper/splice
validation. Canonical semantic refusal does not prove another predecessor unusable:
those edges use exact evaluation. Only explicit certified unavailability is reused
as semantic refusal.

A transformed edge uses compact facts only when:

- it is the same authored-SHY or automatic candidate, within its mandatory segment;
- `line_start < prepared_left_start`; incoming prepared prefixes additionally
  require the independent bounded-floor certificate and `prefix_end < LEFT_start`;
- the LEFT prefix splice and RIGHT splices are certified;
- the LEFT patch has visible clusters and nonempty replacement text, contains no
  U+0020 byte, and has constant Paragraph-base-level logical/shaping association;
- original middle endpoints, single-scalar cluster/bidi topology and unsuppressed
  original-space capacity certificates satisfy the existing safe index.

Absent certification, unsafe UAX, equal/later start, canonical refusal, empty
LEFT/replacement, any LEFT U+0020, uncertain bidi/splice topology or uncertified middle
spacing all use exact evaluation. No BOT-equal-start variant, generated-space compact
scoring, direct patch joining or unsafe-prefix cache exists.

The strict start rule preserves BOT and retry/context requests; see
[discretionary shaping](LINE_DISCRETIONARY.md#certified-search-preparation). Floor is
`max(line_start, adjacent_run_start)` with no incoming prefix, and cannot pass the
prepared splice. Prepared logical/scalar levels equal the Paragraph base, so L1/L2
cannot split a patch cluster; candidate bidi remains unnecessary.

Natural width is exactly `measure_range(line_start, LEFT_start) + LEFT_advance`,
with the existing independent fragment rounding. Effective natural equals natural:
the visible non-space LEFT patch prevents original-middle suffix suppression, and
contains no spacing opportunity itself. Only **unsuppressed** original-space
certificates are needed for middle capacities. There are no per-edge policy calls,
allocations, glyph/display copies or bidi calculations on this path.

The immutable RIGHT prefix is retained into destination states. Its reference-counted
owner also keeps the patch pair alive; future equality compares the existing normalized
value signature, with pointer identity only a fast path. Simple prepared prefixes
can use the compact incoming path below; exact-produced prefixes remain exact.
Cache objects and selected
verification references remain operation-local, not final result children.

Before replay, each selected prepared line reconstructs its ordinary policy request
through the shared discretionary inspector, calls ordinary policy and compares
availability, both logical ranges and both byte sequences, using the actual saved
selected floor and shared applicability helper. A mismatch returns
INVALID_ARGUMENT atomically. Normal planned composition then calls ordinary policy
and shaping again; ordinary justification and per-original-space capacity checks
remain authoritative. Width/capacity/suppression equivalence checks are unchanged.
No intrinsic spacing request is made for generated spaces on exact lines.

## Compact incoming RIGHT prefixes

Composition caches prefix facts once: explicit origin, range/width, visible/run/cluster
counts, suffix safety, any U+0020, mapping topology and constant Paragraph-base bidi
association. Only **prepared discretionary** origin is eligible. Exact discretionary
and reconstruction prefixes remain exact; normalized value equality is unchanged.
Pointer identity never supplies a missing certificate. The per-predecessor edge cache
checks origin as well as value before sharing a compact result. Already-exact results
remain reusable across value-equal origins; DP state equivalence remains normalized
value equality.

A common compact scorer combines optional prefix width, exact original middle range
and optional prepared LEFT width. For safe base endpoints:

```
natural = RIGHT_width + measure_range(RIGHT_end, visible_end)
effective = RIGHT_width + measure_range(RIGHT_end, retained_middle_end)
```

Only soft wraps suppress an ordinary-space suffix. Original unsuppressed capacity
and suppressed-policy-validity certificates apply to the appropriate middle ranges.
HardBreak, Unicode forced and Paragraph-end lines retain existing ragged semantics;
terminal forced separators also publish their required empty continuation record.

For prepared destinations:

```
natural = effective = RIGHT_width + measure_range(RIGHT_end, LEFT_start) + LEFT_width
```

The middle must be strictly nonempty. Neither patch contains a spacing opportunity;
the non-space LEFT prevents trailing suppression, so only unsuppressed middle
certificates are needed. Incoming storage is borrowed; the next boundary's RIGHT
is retained normally. Search can therefore consume A.RIGHT into B, then B.RIGHT
into C without constructing intermediate candidate lines.

`bounded_floor_valid` is independent of no-prefix certification. It promises ordinary
successful availability and identical transform bytes/ranges for every covered
admissible floor strictly before LEFT (trigger start for certified unavailable).
Composition's shared helper uses discretionary admission to validate candidate scope,
EGC/concat floor, mandatory barriers and BOT equivalence. Run-floor promotion,
equal/later floor, direct patch joins or missing certification remain exact. Each
selected prepared line saves its actual explicit floor for ordinary policy comparison
before normal shaping/justification. Equal-width but different-byte lies fail atomically.

Other exact fallbacks: prefix origin not prepared, no visible prefix, any U+0020,
non-base bidi, unsafe suffix, invalid start/end/cluster topology, empty logical line,
unsafe destination, uncertified destination, LEFT empty/space/bidi restriction, and
missing middle cluster/capacity/suppression certificates. Generated spaces never
reach intrinsic spacing. No candidate bidi, glyph/display copying, per-query allocation
or callback occurs on an eligible compact edge.

There are still O(C²) candidate fact pairs in ordinary fixtures. Shared admission
also validates the bounded base-opportunity interval; no linear-time or strict
constant-time total edge-processing claim is made. No path is dropped heuristically.

Current reproducible real `en-us` work ("full" means transient whole candidate line):

| Fixture | Candidates | Uncertified full | No-floor-certificate full | Bounded full | Preparations | Prefix safe / prepared | Bounded allocations |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Ordinary 64 | 64 | 0 | 0 | 0 | 0 | 0 / 0 | 187 |
| Ordinary 256 | 256 | 0 | 0 | 0 | 0 | 0 / 0 | 239 |
| Ordinary 1024 | 1024 | 0 | 0 | 0 | 0 | 0 / 0 | 291 |
| English prose 64 | 76 | 846 | 66 | 0 | 12 | 360 / 66 | 635 |
| English prose 256 | 306 | 14,075 | 1,225 | 0 | 50 | 6,350 / 1,225 | 1,902 |
| Dense English 64 | 192 | 16,448 | 11,912 | 0 | 128 | 4,160 / 8,128 | 4,321 |
| Dense English 256 | 768 | 262,400 | 195,080 | 0 | 512 | 65,792 / 130,816 | 16,663 |

Dense 256 bounded search makes zero ordinary discretionary-policy calls, 1,024 shaper
calls and 2,048 resolver calls, all for canonical preparations. Prose 256 uses
zero / 100 / 200 respectively. Final ordinary replay is separate. Exact reference
materializations remain 295,296 and 46,971. Ordinary 1024 retains 524,800 safe queries,
1,023 intrinsic calls, 4,083 states and no incoming queries or candidate artifacts.
Example GCC Release dense-256 times are 9.97 / 8.90 / 8.73 / 0.25 seconds for exact,
uncertified, no-floor-certificate and bounded paths; prose-256 times are
1.12 / 0.33 / 0.06 / 0.04 seconds. Timings are informational only.

## Integer scoring

All lengths/capacities remain Q31.32 inches. For a soft line, demand is measure minus
effective natural width. Positive demand uses stretch; negative demand uses shrink.
For a final/forced line, nonnegative unused space has zero badness and DECENT
fitness. Excess width is still scored against shrink capacity. Final justification
retains its existing ragged final/forced policy; this scoring capacity does not
silently apply variable adjustment to those lines.

With nonzero demand magnitude R and matching capacity K, compute
`q = floor(R * 65536 / K)` using the portable product/divisor helper, then
`badness = min(10000, floor(100 * q³ / 2^48))`.
Zero demand gives zero; zero capacity gives 10000. Ratios at least five saturate
before multiplication. Otherwise q is below 327680 and `100*q³` is below 2^64.
No floating point, compiler-wide integer or saturating score arithmetic is used.

Fitness is DECENT through half capacity; larger shrink is TIGHT; stretch through
capacity is LOOSE and beyond it VERY_LOOSE. Zero matching capacity with nonzero
demand gives TIGHT or VERY_LOOSE. Caller parameters determine:

- `(line_penalty + badness)²`;
- squared authored or automatic discretionary penalty (ordinary/unsafe/mandatory
  endpoints have zero break penalty);
- adjacent-fitness demerits when fitness differs by more than one;
- double-discretionary demerits for consecutive authored/automatic selections;
- final-discretionary demerits when the previous line ended discretionarily.

Every addition/square is checked u64 arithmetic; overflow returns LIMIT. Actual
justification stays within hard capacities. Selected score records expose natural
and effective widths, stretch/shrink, suppression, residual at capacity, fitness,
badness and line/cumulative demerits. The residual is a scoring fact; ragged final
justification remains separately available in the ordinary child result.

## Replay, ownership and proof

After choosing predecessor chains, the optimizer replays the complete plan once,
then calls ordinary justification. It checks every selected line's natural/effective
width, stretch/shrink and suppression against candidate facts. A mismatch is an
operational invariant failure, not a new optimization iteration. Glyphs, clusters,
display bytes and mappings use the existing composition-owned representation.
Automatic INSERTION retains a zero-length logical anchor; REPLACEMENT identifies
real consumed word bytes. Provenance continues through itemization mappings.

All owned state, candidate patches and partial children use the caller allocator.
Operational failure leaves the complete report untouched. Semantic failure publishes
no result. Intermediate patches do not become a final lifetime dependency. No lower
result, glyph metric, logical text or authored source is mutated.

Tests include exhaustive small complete-path enumeration against planned composition,
greedy differential output, global-vs-greedy selection, penalties, portable badness,
unsafe width changes, RIGHT insertion spacing, exact prefix equality, terminal
synthetic lines, malformed plans, semantic refusals, nondeterministic replay,
allocation failures, detached source/CST, locality and canonical native/Wasm values.
See [VALIDATION.md](VALIDATION.md).

The optional [compiled Liang provider](HYPHENATION_LIANG.md) now supplies audited
US English/Danish candidates through the existing generic provider boundary. Its
real-data integration uses the same unchanged scoring and discretionary machinery.
The exact implementation remains the correctness oracle. The editor always uses
interactive optimization; Liang runs only when the document's `hyphenation` selects it. Real-data
work counters isolate remaining incoming-prefix, BOT-sensitive, unsafe and spacing-complex
costs. Further optimization needs separate proofs. Synthetic expansion is independently available above justification and explicitly available to paragraph scoring. Fixed-line tracking and protrusion remain independently available above expansion. Tracking-aware scoring consumes the same fixed-line semantics; Paragraph-local baseline geometry and continuous Paragraph block flow are available downstream; fixed-extent pagination is available downstream.

The standalone [font-expansion layer](FONT_EXPANSION.md) derives bounded synthetic horizontal
scales from immutable fixed-line justification. It consumes only residual after word
spacing, groups retained measurement fragments across final bidi runs, excludes
suppressed clusters and publishes exact rational transforms without glyph mutation.
The paragraph optimizer can explicitly consume the same capacities and owns an ordinary
final expansion child when its expansion policy is supplied. Word spacing is exhausted
first; expansion changes fit only when spacing alone is insufficient, with an explicit
caller-controlled expansion demerit multiplier. NULL policy retains previous selection,
scoring and compact-search behavior. The optional [margin-protrusion layer](MARGIN_PROTRUSION.md) consumes tracked lines as
physical-edge optical metadata. Protrusion preserves logical advances; paragraph scoring
remains unchanged.

`LITRYN_BUILD_TRACKING=ON` requires FONT_EXPANSION and links only
`litryn::font_expansion`. [Tracking](TRACKING.md) consumes post-expansion
residual through additive physical-neighbor adjustments on soft lines. Suppressed
clusters break adjacency; unsuppressed spaces remain policy-controlled neighbors.
Tracking deltas, word-space deltas and expansion scales are separate geometry.
`LITRYN_BUILD_MARGIN_PROTRUSION=ON` requires TRACKING and links only
`litryn::tracking`. Its logical advance is the post-tracking width; its glyph bound
remains expansion-only. Final bidi visual order supplies physical
LEFT/RIGHT edges; suppressed spaces are excluded, while final/forced lines remain
eligible. Caller allowances are absolute Q31.32 values bounded by expanded edge
geometry. Optical advance never replaces logical advance; this service performs no positioning.
Run `python3 tools/validate.py tracking` and `python3 tools/validate.py margin_protrusion`
for focused validation. Protrusion never changes paragraph break selection.

## Tracking-aware fit and replay

`tracking_policy` / `tracking_user` use the ordinary fixed-line tracking callback.
NULL preserves expansion-only and legacy behavior, work and allocation structure;
no tracking index or selected tracking records are created. The exact optimizer
remains exhaustive. Its tracking-enabled candidate path builds ordinary expansion
through a private view builder, including proportional distribution and exact scales,
then ordinary tracking over the candidate's final visual clusters. Expansion policy
is called once per fragment, not once for scoring and again for tracking. Tracking
policy semantic refusal discards the candidate, allowing another complete path.
Operational callback, allocation and arithmetic errors abort atomically, including
errors from candidates that would lose on score. Expansion-only evaluation retains
its allocation-free fragment visitor when tracking is disabled.

For demand magnitude R and matching word-space, expansion and tracking capacities
S, E and T, consume S, then E, then T. Fit capacity is S when R<=S, S+E when
R<=S+E, otherwise S+E+T. Checked sums feed the existing integer cubic badness and
fitness thresholds. Thus later capacity cannot improve an earlier-satisfied line.
If tracking applies A, its badness is `badness(abs(A), T)` and its additional cost
is that value times caller `tracking_badness_demerits`, with checked multiplication.
Unused tracking costs zero. Existing expansion/discretionary/fitness costs are
independent. Final/forced lines have no expansion or tracking capacity and retain
ragged semantics.

`expansion_lines.post_residual` remains the residual before tracking. Parallel
`tracking_lines` publish capacity, applied amount, post-tracking residual, badness
and demerits. Final replay owns ordinary composition, justification, expansion and
tracking children, destroyed in reverse order. Search never duplicates final tracking
distribution. Replay checks widths, spacing adjustment/residual, expansion capacity/
applied/residual and tracking capacity/applied/residual. Downstream protrusion can
consume the owned tracking child directly; optical allowances never enter scoring.

## Certified physical tracking pairs

Interactive options optionally supply `tracking_intrinsic` and its user pointer.
Without it, a tracking-enabled request uses exact reference traversal. The intrinsic
pair request includes immutable display/provenance/font/shaping facts and proved
base-level physical directions, but no expansion scale or expanded width. Certification
promises ordinary policy success and identical valid capacities for those physical
identities under **every valid expansion scale**. An uncertified response must have
zero, nonadjustable capacity; it means exact evaluation, never zero flexibility.
Malformed certificates are INVALID_INTRINSIC_POLICY; operational errors are fatal.

Original cluster eligibility additionally requires one stored scalar per nonempty
cluster, scalar/run level equal to Paragraph base and exact cluster boundaries.
Consequently physical order is increasing logical order for base LTR and decreasing
for base RTL. Mixed/uncertain bidi falls back; no candidate bidi is used to guess.
A Paragraph-local adjacent-boundary prefix index certifies original pairs once and
answers retained-range totals/uncertified counts without pair scans. Portable two-limb
unsigned prefix sums may exceed one layout unit: only the actual queried line total
is narrowed with overflow checking. Ragged suffixes and mandatory segments cannot
create a setup-only capacity overflow. Mandatory
separators and unsupported clusters are barriers. The existing retained suffix proof
excludes suppressed clusters; no adjacency bridges across them.

Only tracking-enabled preparations lazily cache neutral cluster descriptors and
proved physical sequences in composition-owned immutable patch storage. Internal
LEFT/RIGHT pairs are certified once and aggregate capacities cached. The optimizer
combines optional RIGHT prefix, original middle and optional LEFT patch in physical
order (reversed pieces for base RTL), adding at most two cross-pair certificates per
query. Those calls are counted separately from original-index and internal-patch
calls. Empty/non-base clusters, any uncertified internal/cross pair and all prior
compact ineligibility rules fall back exactly. Direct patch joins remain exact.
There is no candidate glyph/display copying, allocation or bidi on certified queries.
O(C²) lightweight queries remain; no linear-breaking claim is made.

After ordinary final tracking, every selected compact line is checked pair-by-pair
in the published physical order. Reconstructed intrinsic requests must certify and
match adjustable/stretch/shrink individually. Swapping capacities while preserving
totals still fails with INVALID_ARGUMENT and unchanged caller report. Ordinary
fixed-line policy remains final authority.

The optional [line baseline geometry](LINE_GEOMETRY.md) service consumes completed margin
protrusion. The current geometry order is composition → word-space justification →
font expansion → tracking → margin protrusion → line baseline geometry. Required
caller font ascent/descent and Paragraph struts determine typographic boxes in
Q31.32 inches, positive downward from a separate zero origin for each Paragraph.
Horizontal logical/optical advances, glyph geometry and paragraph scoring stay
unchanged. Empty lines retain positive strut boxes; the downstream block-flow service translates
them onto one continuous axis. Fixed-extent pagination consumes that flow. Enable `LITRYN_BUILD_LINE_GEOMETRY=ON` with
MARGIN_PROTRUSION and its lower chain; the target links only margin protrusion.

The optional [Paragraph block flow](BLOCK_LAYOUT.md) service adds continuous positive-down
Q31.32-inch placement above Paragraph-local line geometry. Enable
`LITRYN_BUILD_BLOCK_LAYOUT=ON` with LINE_GEOMETRY and its lower targets. The sole
direct dependency is `block_layout → line_geometry`; neither optimizer scoring nor
lower geometry changes. Optional caller before/after spacing defaults to zero,
retains first/last spacing and adds adjacent spacing without margin collapse.
Line start/baseline/end coordinates are translated exactly; inline origin remains
zero and lower inline/optical values remain authoritative. The complete pipeline
is paragraph selection → composition → word-space justification → font expansion
→ tracking → margin protrusion → line baseline geometry → Paragraph block flow.
Fixed-extent pagination consumes this flow.

The optional [fixed-extent pagination service](PAGINATION.md) consumes block layout only.
`LITRYN_BUILD_PAGINATION=ON` requires BLOCK_LAYOUT; no optimizer or backend dependency
is introduced. It losslessly partitions the complete flow into positive-down,
page-local Q31.32-inch logical content frames. Spacing is retained even when it
creates blank pages. Physical lines remain atomic: cutting nominal boundaries snap
to the line start, and oversized lines receive one overfull page. Baselines and
line intervals are translated, never recomputed. No reflow, page margins, keep or
widow/orphan rules, horizontal scoring changes or glyph positioning occurs.

## Source-owned editor policy

The common text-layout coordinator calls the interactive service for every
paragraph-wide composition: `score-only` (justify only), `fit-first` (start or justify)
and documents without a composition record (fit-first, start, no automatic
hyphenation). Its spacing
callback and intrinsic certificate share actual natural-advance percentage arithmetic.
It borrows optimizer-owned composition/justification and applies finite caller-owned
search budgets; no operational failure selects greedy output. The exact entry remains
the independent oracle. See [EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md) for the current
scoring constants, overfull limitation, ownership, limits and unfinished mechanisms.

## Document policy integration

An optional per-line fitting callback is shared by exact candidate justification and
selected replay. Scoring consumes that line's target; selected records retain target,
left/right allowances and fitting flags, all checked against replay. NULL fitting
retains the request-wide scoring contract. An optional fitting intrinsic certificate
admits proved base-level, nonbacktracking physical edge facts after suppression.
Original ranges and compact prepared LEFT/RIGHT clusters share that index.
Nonbacktracking means every glyph's x advance is nonnegative, not merely a
nonnegative cluster sum. Prefix counts include the suppressed suffix because
ordinary fitting inspects it too; optical edges still exclude suppressed clusters.
Prepared pieces retain the same glyph-level predicate. Unproved candidates run
ordinary fitting even when they would lose; selected replay cannot replace this
operational-error obligation. Unknown
or withheld cases remain exact; selected replay checks target/allowances/flags.
The product callback uses the same immutable punctuation table as ordinary fitting. Optimizer-owned
expansion/tracking children remain the final adjustment authority in the editor route.

The owning source/profile contract and remaining acceptance are in
[EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md).

## Original-identity patch reuse

The interactive coordinator may retain an operation-local ORIGINAL identity proof
on a RIGHT prefix. It proves exact bytes, one shaping/measurement fragment,
cluster/glyph geometry, native base levels and unchanged source-independent policy
requests. It keeps the real prefix and future floor, and separately rounds prefix
and middle fragments. Prepared LEFT spaces require exact original request identity
and the original unsuppressed spacing certificate; generated/changed or trailing
patch spaces stay exact. This proof runs for every prepared LEFT patch that carries
a space, including spacing-only requests without tracking or optical fitting. Ordinary replay remains authoritative. See
[EDITOR_PROSE](EDITOR_PROSE.md#within-preparation-reuse) for the finite proof and
outgoing reconstruction contract. This is not cross-revision caching.

The separately optional `reconstructed_spacing_intrinsic` entry admits actual
shaped ORIGINAL-space metrics, including changed suppressed suffixes. A retained
ordinary reconstruction owns both patches. Reuse reruns admission with the actual
line start and incoming floor: both must precede its LEFT start, and canonical
success must have required a concat-safe join above its original run/line floor.
This preserves retry probes and BOT/EOT flags without normalizing floors. The
selected request reconstructs again and compares every patch/cluster/glyph field
before ordinary final replay. Each preparation and verification consumes a
materialization. NULL preserves the old generic route. The implementation proof,
callback guarantees, local fallbacks and independent oracles are in
[EDITOR_PROSE](EDITOR_PROSE.md#outgoing-reconstruction-equivalence).

## Optional fit-first selection

Zero/default selection preserves the legacy objective and counters. FIT_FIRST compares
checked total positive actual inline overflow before the existing demerit, automatic
break, discretionary break, line-count and deterministic tie ordering. Overflow uses
ordinary spacing/expansion/tracking and optical targets; unused final/forced shrink
does not reduce it. Roots, mandatory summaries, state dominance and endpoint bounds
retain both objective components. The strict endpoint bound runs after required
candidate policy work, preserving failures on losing candidates. Selected replay
checks final advance and overflow. No width cutoff, beam search or greedy fallback
is introduced. `litryn.paragraph_optimizer_quality` uses an independent exhaustive
path oracle; the native document selects this mode only for `objective: fit-first`.
See [EDITOR_PROSE](EDITOR_PROSE.md) for current measured capacity restrictions.

## History-independent active frontier

The uniform fast search can fold the active states at one finalized break when
adjacent-fitness, consecutive-discretionary and final-discretionary costs are all
zero and every incoming reconstruction prefix is absent. Every outgoing edge then
has the same facts, new fitness/prefix key and score increments for those states.
The representative minimizes overflow, score, automatic/discretionary counts,
line count and original state index. All stored states and their indices remain;
groups retain source order, so ordinary state creation/replacement and final ties
remain the reference traversal's ties. Variable placement and transformed prefixes
are excluded. Nonzero history costs and expansion/tracking/optical-fitting paths
retain the full active frontier and their existing work controls.

A componentwise maximum of the cumulative counters certifies arithmetic for losing
paths. If needed, that additional scoring check consumes an edge unit too; a
costlier two-state group is therefore left unfolded. The terminal endpoint keeps
its original traversal and bound-pruning order. Group finalization scans only its
already charged states once, invokes no callbacks and materializes no candidates.
No widths, penalties, runtime allowances or selected typography are changed.
The separate exhaustive search and independent numerical enumerator remain controls.

`tests/fixtures/flow` retains current-input regression witnesses for uniform report,
long paragraph and automatic discretionary capacity. The trusted-fixture test tool
`litryn_native_paint_tests --evaluate-flow-budget FILE` reports sizing and final
composition allowances separately, with no persistent reuse. The editor's unchanged
per-stage bounds remain 16,384 / 65,536 / 262,144 / 4,096.
