# Fixed-line tracking

`litryn::tracking` is an optional private C17 derived geometry service. Enable
`LITRYN_BUILD_TRACKING=ON` with FONT_EXPANSION and its lower stack. It defaults OFF
and links only `litryn::font_expansion`. Margin protrusion requires TRACKING and
links only `litryn::tracking`. Paragraph optimization depends downward on tracking; tracking has no optimizer dependency. No shaping backend, Unicode library, editing, renderer, filesystem,
network or C++ compiler is needed by the tracking target.

```text
composition → word-space justification → font expansion → tracking → margin protrusion
```

Tracking is signed **additive separation between physical visual cluster neighbors**.
It consumes only the residual after ordinary fixed-line font expansion. It never
reshapes, changes glyph metrics/font identity, rewrites mappings, reruns bidi or
redistributes earlier adjustments. There is no default tracking amount. This service
is residual-driven flexibility, not constant authored letter-spacing: in source it is the
justification range `letter-spacing`. The text property `tracking` is fixed letter spacing, a
separate contribution composition puts in each line's natural advance before this service runs
(line_compose.h `litryn_fixed_tracking_line`, EDITOR_TYPOGRAPHY "Fixed tracking"); this service
neither reads nor scales it, and glyph geometry keeps both terms apart (`tracking_delta`,
`fixed_tracking`). The range's `desired` value is set on every line before any service runs, as
composition's desired letter spacing (line_compose.h `litryn_desired_line`, EDITOR_TYPOGRAPHY
"Justification ranges"); this service's capacities are the range's distances from it, and glyph
geometry keeps that term apart too (`desired_letter_spacing`).

## Authority and ownership

`litryn_tracking_build(allocator, request, report)` borrows a font-expansion result
and its immutable lower chain. Source, tokens and CST need not survive. The result
owns line, opportunity and adjustment vectors; `litryn_tracking_get` exposes them as
immutable arrays. Opportunity display pointers borrow the lower composition's byte
buffer. Destroy protrusion, tracking, expansion, justification and composition in
that order. No callback pointer or request object is retained.

Only nonempty SOFT_WRAP lines discover opportunities. Final, HardBreak,
Unicode-forced and synthetic final/display-only lines retain the expansion advance,
with zero opportunities, adjustments and residual. NULL policy publishes no
opportunities: every capacity would be zero, so no pair can move and the expansion
geometry is preserved exactly. Discovering and describing every pair cost about 7% of a
110-page report's keystroke for nothing.

## Visual adjacency and suppression

Walk each eligible line's final `visual_clusters` exactly once, from physical LEFT
to RIGHT. Each pair of consecutive effective nonempty-display clusters produces one
opportunity. There is no opportunity before the first or after the last cluster;
one-cluster lines have none. Zero-glyph clusters with display bytes remain neighbors.

Line-end-suppression adjustments identify logical cluster ranges. A suppressed
cluster **breaks the adjacency chain**. No opportunity touches it and no new pair
bridges across it, even if bidi puts it between other visual clusters. Empty-display
associations also break the chain. Unsuppressed explicit and ordinary U+0020 are
normal neighbors. Policies decide which pairs are adjustable. An ordinary space may
retain both a word-space adjustment and neighboring tracking adjustments.

Opportunities and distribution order are line order, then physical visual order.
Logical offsets never stand in for visual adjacency. No new bidi pass occurs.

## Policy facts and capacities

`litryn_tracking_policy_fn` receives linebreak authority and independent `left` and
`right` cluster descriptors. There are no line/cluster publication ordinals in the
policy request. Each descriptor contains:

- Actual composed display bytes, logical association and affinity.
- The union of visible mapping origins: ORIGINAL=1, REPLACEMENT=2, INSERTION=4,
  reusing font-expansion constants. Zero-display deletion mappings add no origin.
- Key, face, script, UPEM, shaping direction and separate final direction/level.
- Signed aggregate design advance, natural cluster advance, exact expansion ratio
  and conservatively rounded expanded cluster advance.

Borrowed display bytes are valid synchronously during the callback. The policy is
deterministic and must not mutate/reenter the operation. It returns `adjustable`,
`stretch` and `shrink` in nonnegative Q31.32 layout units. Nonadjustable requires
both capacities zero. Negative or contradictory capacity publishes
`LITRYN_TRACKING_INVALID_POLICY`, a NULL result and line/opportunity diagnostic.

There is deliberately no local glyph-width shrink cap: negative tracking may create
optical overlap. The caller owns that limit. A positive target, capacity bounds and
checked final arithmetic keep line advance nonnegative.

## Geometry and arithmetic

The shared fragment-measurement helper sums all signed glyph x advances for a cluster,
scales once by size/UPEM using nearest/ties-even Q31.32 arithmetic, then takes its
magnitude. It does not sum independently rounded glyphs. A zero-glyph cluster has
zero natural width but may still receive tracking capacity around it.

A per-line cluster index maps expansion adjustments to their exact rational scales,
using 1/1 elsewhere. Overlapping ranges or zero scale components are invariant
failures. Each expansion adjustment is inspected once, not once per pair. Descriptor
width is `floor(natural_advance * numerator / denominator)`, computed using the
portable integer product/ratio helper. Word-space and tracking deltas are excluded
from this glyph-width descriptor.

For input expansion residual R, sum capacities with checked arithmetic and choose
stretch for R>0, shrink for R<0. With A=min(abs(R), total matching capacity C), use:

```text
q_i = floor(A * cumulative_capacity_i / C)
delta_i = q_i - q_(i-1)          # negate for shrink
final_advance = expansion.final_advance + sum(signed delta_i)
residual = target - final_advance
```

No division occurs when A=0. Publish only nonzero adjustments, each referring to the
opportunity and both clusters. Distribution cannot overshoot capacity. Integer
product/ratio, checked signed sums and totals use no float, double or `__int128`.
Operational callback, allocation, overflow or invariant errors release all staging
and leave the caller report byte-for-byte untouched. Overflow is LITRYN_ERROR_LIMIT.

## Downstream interpretation

Glyph geometry accumulates each signed tracking delta between the two
physical neighbors while traversing visual order. It also accounts for word-space
displacements separately and applies expansion ratios only to shaped glyph geometry.
These are three distinct mechanisms:

- Word-space delta: additive spacing associated with a space cluster.
- Font-expansion scale: rational horizontal transformation of retained glyph geometry.
- Tracking delta: additive separation associated with a physical cluster pair.

Tracking deltas are never multiplied by an expansion ratio or protrusion allowance.
Tracking implements no absolute positions, renderer, caret geometry or vertical layout;
the separate line-geometry layer now supplies Paragraph-local baselines.

Margin protrusion now borrows tracking. Its logical line advance is tracking's final
advance, but edge glyph bounds still use only shaped geometry and expansion scale.
`optical_advance = tracking.final_advance - left_protrusion - right_protrusion`.
Tracking does not change edge identities. Final lines can still protrude while
remaining untracked. A NULL tracking policy preserves the accepted protrusion value
and work fingerprint.

## Work and validation

Storage is three geometrically grown result vectors plus one reused per-line scale
index. Work is O(lines + eligible visual clusters + glyph/mapping associations +
spacing/expansion adjustments + opportunities), with no pairwise cluster scan.
Descriptors are measured once per effective cluster and reused for its next pair.
Work counters record these visits, policy calls, capacities, distribution and peak
opportunities. The scale scratch is O(maximum eligible line cluster count).

Run `python3 tools/validate.py tracking` and `python3 tools/validate.py margin_protrusion`.
Tests independently compare pairs with final visual order and lower geometry, cover
sequential adjustment/distribution, bidi, origins, zero/multiple glyphs, failures,
source lifetime, locality and a 2048-cluster line. Native/Wasm fingerprints serialize
values and display bytes, never pointer addresses or padding. Optional HarfBuzz tests
prove zero extra shaping. Expansion-aware exact/interactive optimizer fingerprints
remain unchanged before/after constructing and destroying these layers.

[Paragraph optimization](PARAGRAPH_OPTIMIZATION.md) can consume tracking after spacing
and expansion with explicit tracking badness demerits. The standalone service remains
unchanged: it supplies final physical pairs, distribution and geometry. Exact candidate
analysis uses private view builders and actual expansion scales. Interactive search
uses base-level physical-order proofs and explicit scale-invariant pair certificates,
with exact fallback for uncertified pairs. Final replay verifies capacities per pair.
Protrusion remains post-break optical metadata.

The optional [line baseline geometry](LINE_GEOMETRY.md) service consumes completed margin
protrusion. The current geometry order is composition → word-space justification →
font expansion → tracking → margin protrusion → line baseline geometry. Required
caller font ascent/descent and Paragraph struts determine typographic boxes in
Q31.32 inches, positive downward from a separate zero origin for each Paragraph.
Horizontal logical/optical advances, glyph geometry and paragraph scoring stay
unchanged. Empty lines retain positive strut boxes; downstream block placement, pagination and
page-local glyph geometry preserve them. Enable `LITRYN_BUILD_LINE_GEOMETRY=ON` with
MARGIN_PROTRUSION and its lower chain; the target links only margin protrusion.

## Positioned geometry consumer

[Glyph geometry](GLYPH_GEOMETRY.md) validates each adjustment against its published
opportunity and immediate physical visual neighbors. It adds the unscaled signed
delta after the LEFT cluster's shape and word-space contributions. Suppressed or
empty-display barriers cannot be crossed, and duplicate deltas are rejected.
The completed physical pen must equal ordinary tracking's `final_advance` exactly.
Protrusion remains optical metadata and does not move positioned glyphs.

## Document policy integration

A justified paragraph's letter spacing (`letter-spacing: (min:, max:)`, a signed share of the
face's own space, LANGUAGE_12 §6) is this service's document policy. It admits only compatible
ORIGINAL physical Latin/LTR cluster neighbors with positive native advances, equal
supplied font and exact semantic size.
Spaces, mixed provenance, mixed font/size and unproved joining material are excluded.
Each side's capacity is that share of the face's own U+0020 advance, unexpanded, at the pair's
actual semantic size (not root size/UI pixels): round(round(space × size / upem) × share), at most
5% of the space either way. The layout reads each shaped face's space once, through the host's face
metrics; a face without U+0020, or a host without face metrics, gives no capacity. Its min and max
are inert in a paragraph that is not justified and remain residual-driven after glyph scaling;
final/forced lines stay ragged. Its desired value sets every line of every paragraph.
The app's microspacing Example demonstrates nonzero pairs with source/history editing.

The owning source contract and remaining acceptance are in
[EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md).
