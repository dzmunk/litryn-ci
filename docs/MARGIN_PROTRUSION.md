# Fixed-line optical margin protrusion

`litryn::margin_protrusion` is a private optional immutable derived layer above
`litryn::tracking`. Enable `LITRYN_BUILD_MARGIN_PROTRUSION=ON` together with
TRACKING and its required lower stack. The default is OFF. It needs no
paragraph optimizer, font backend, Unicode engine, editing layer, filesystem,
network, renderer, C++ compiler or resource loading.

```text
composition -> justification -> font expansion -> tracking -> margin protrusion
```

## Meaning and authority

Protrusion is a nonnegative allowance at each physical LEFT and RIGHT visual edge.
It does not translate glyphs or change logical width, breakpoints, shaping, bidi,
font identity, spacing adjustments or expansion transforms. There are no built-in
punctuation values and no absolute page coordinates.

`litryn_margin_protrusion_build(allocator, request, report)` borrows the ordinary
tracking result and its immutable lower chain. Source, tokens and CST may
already be destroyed. The result owns only dense line/opportunity/adjustment vectors;
`get` exposes immutable records and the borrowed tracking pointer. Destroy the
protrusion result before tracking and expansion and its lower results.

Every physical line with an effective display cluster is eligible, including
Paragraph-final, HardBreak, Unicode-forced and synthetic display-only continuations.
No logical bytes are required for a generated display-only edge. A displayed cluster
with zero glyphs/advance is still inspected; it can receive only zero allowance.
Empty lines publish no opportunities. NULL policy still discovers opportunities,
with zero enabled edges and no adjustments.

## Physical edge discovery

The published composition `visual_clusters` sequence is the sole physical order.
The engine does not infer edges from logical positions or rerun bidi. It scans from
each physical end until finding a nonempty display cluster that is not suppressed.
One cluster may supply both sides, with two independent policy calls.

Justification's LINE_END_SUPPRESSION records cover cluster ranges, not necessarily
single spaces. The engine scans those records once per line and validates their
contiguous logical suffix before using a constant-time range test during the visual
scans. Thus logically trailing suppressed spaces are excluded even when bidi puts
them on the physical left. Unsuppressed ordinary and explicit spaces remain edges;
policy can decline them. Zero-display deletion associations are not visible edges.

## Intrinsic policy

`litryn_margin_protrusion_policy_fn` receives linebreak authority, the exact edge
cluster's synchronous borrowed display bytes, and `litryn_margin_protrusion_geometry`:

- Physical side and original logical association/affinity.
- Union origin mask using font expansion's ORIGINAL=1, REPLACEMENT=2, INSERTION=4.
- Key, face, script, UPEM, shaping direction, and separate final level/direction.
- Signed aggregate design advance and natural cluster advance.
- Exact expansion ratio and the conservatively expanded cluster advance.

There are no line/cluster array indexes in policy authority. Generated/replacement
bytes come from composition, never reconstructed source text. Only mappings with
nonempty display overlap contribute origin bits; a mixed-origin cluster publishes
the full union. Final L1 subdivision may change final direction without changing
shaping direction.

The synchronous deterministic policy returns `enabled` and absolute Q31.32 `amount`.
It must not mutate inputs or reenter the build. Disabled requires zero; every amount
must be nonnegative and no greater than the expanded cluster bound. Both sides
combined must not exceed the logical line advance. Zero enabled amount is valid but
publishes no adjustment. No value is silently clamped.

Malformed limits publish semantic `LITRYN_MARGIN_PROTRUSION_INVALID_POLICY` with a
NULL result and line/opportunity diagnostic. A combined-line refusal uses SIZE_MAX
for opportunity. Operational callback, allocation, invariant and overflow errors
leave the complete caller report byte-for-byte untouched and release all staging.
Overlapping expansion ranges or zero scale components are invariant errors;
arithmetic overflow is `LITRYN_ERROR_LIMIT`. Retry with immutable inputs is supported.

## Exact measurement and scale

The shared `fragment_measure` helper measures one cluster by aggregating all signed
x advances, applying one nearest/ties-even size/UPEM conversion to Q31.32, and taking
the absolute magnitude. Multiple-glyph clusters are never independently rounded.

The engine scans each line's expansion adjustments once for the two selected edges.
Ranges are checked for overlap and use their published reduced rational scale. A
cluster without a nonzero expansion adjustment uses 1/1. The validity bound is:

```text
expanded_cluster_advance = floor(natural_cluster_advance * numerator / denominator)
```

This uses the portable integer product/ratio helper, without floating point or
compiler-wide integers. Word-space and tracking additive displacements are not included. The
bound need not sum to the expanded measurement fragment's width; that fragment's
stored ratio remains authoritative for glyph geometry. Tracking supplies the logical line width.

## Published values

Opportunities are in line order, LEFT then RIGHT, and carry publication indexes,
display range, intrinsic geometry, enabled state and amount. Positive enabled amounts
produce adjustment records referring to that opportunity/cluster/side. Line records
retain both edge identities, array ranges and:

```text
logical_final_advance = tracking.lines[line].final_advance
optical_advance = logical_final_advance - left_protrusion - right_protrusion
```

All sums and bounds are checked; optical advance cannot become negative. Glyph geometry
places optical origins from explicit fitting and keeps advancing with
`logical_final_advance`. Optical advance is a fitting descriptor, not a replacement
inline advance. No positioning, rendering or outline inspection occurs here.

Paragraph optimization consumes tracking after spacing and expansion, and owns an
ordinary tracking child that protrusion can borrow. It has no protrusion dependency.
Protrusion-aware breaking, vertical geometry and pagination remain outside this layer.

## Work and validation

Work is linear in input lines, per-line suppression/expansion adjustments, the visual
clusters examined at the two ends, and the glyph/mapping associations of those edges.
No whole-document bitmap, glyph array or geometry scratch is allocated. Three result
vectors grow geometrically. Counters expose line/edge/callback counts, visual visits,
suppression/expansion adjustment inspections, skipped suppressed clusters, glyph and
mapping inspections. No elapsed-time gate is used.

Run `python3 tools/validate.py margin_protrusion`. Tests cover physical bidi edges,
suppression, explicit spaces, final/forced/display-only lines, scale bounds, generated
and mixed origins, failure atomicity, lower snapshots, detached source, locality and
long lines. Canonical fingerprints contain values rather than pointers/padding.
The optional vendored HarfBuzz smoke proves zero added shaping and unchanged parent
scale. See [VALIDATION.md](VALIDATION.md) for current evidence.

Paragraph optimization optionally consumes tracking as a third bounded mechanism
after word spacing and expansion. Tracking policies see actual distributed expansion
scales on exact candidates and final replay; compact search requires an explicit
scale-independent pair certificate. Protrusion remains downstream optical metadata
and contributes no capacity or demerits. The standalone services and glyph geometry
remain immutable; see [PARAGRAPH_OPTIMIZATION.md](PARAGRAPH_OPTIMIZATION.md).

The optional [line baseline geometry](LINE_GEOMETRY.md) service consumes completed margin
protrusion. The current geometry order is composition → word-space justification →
font expansion → tracking → margin protrusion → line baseline geometry. Required
caller font ascent/descent and Paragraph struts determine typographic boxes in
Q31.32 inches, positive downward from a separate zero origin for each Paragraph.
Horizontal logical/optical advances, glyph geometry and paragraph scoring stay
unchanged. Empty lines retain positive strut boxes; block placement, pagination and
glyph geometry preserve them. Enable `LITRYN_BUILD_LINE_GEOMETRY=ON` with
MARGIN_PROTRUSION and its lower chain; the target links only margin protrusion.

## Document policy integration

The separate document coordinator now consumes optical allowances through explicit
per-line fitting and glyph origin placement. With `protrusion: true` it supplies the
finite Latin edge table from [EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md#optical-fitting-decision), using composed
display bytes and actual physical edges. Stable natural metrics supply identical
allowances before adjustment and after tracking; this service validates them against
final expanded bounds. No silent clamping or iterative reoptimization occurs. This
low-level service itself still preserves advances and performs no translation.

The owning source/profile contract and remaining acceptance are in
[EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md).
