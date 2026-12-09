# Fixed-line horizontal font expansion

`litryn::font_expansion` is an optional private derived layer above ordinary
word-space justification. This layer is **post-word-space, fixed-line, synthetic horizontal
geometry**. It does not reshape or change font identity. The standalone service fixes
line breaks; paragraph optimization can consume this same analysis during search. It is not variable-font `wdth`, another face/size, tracking or kerning.

`LITRYN_BUILD_FONT_EXPANSION` defaults OFF and requires
`LITRYN_BUILD_JUSTIFICATION=ON`. The target links only `litryn::justification`.
Core and all lower modules remain independent. No renderer, font backend, Unicode
engine, filesystem, network, Python or C++ dependency is added. The optional
HarfBuzz smoke is a separate test consumer, not a runtime dependency.

## Authority, ownership and API

`litryn_font_expansion_build(allocator, request, report)` borrows an immutable
`litryn_justification_result`. Its composition/lower chain supplies final glyphs,
clusters, mappings and typography. Source, tokens and CST can already be destroyed.

The result owns dense line/opportunity/adjustment vectors only. `get` exposes
immutable arrays and the borrowed justification pointer; `destroy` releases owned
storage. Lifetime is:

```text
font_expansion <= justification <= composition <= linebreak <= typesetting
               <= itemization <= typography <= authored
```

No composition or justification array, logical/display byte, glyph metric, glyph ID,
font identity or word-space adjustment is mutated or copied wholesale. No callback
pointer, backend token or absolute final x coordinate is retained.

Operational errors leave the complete report untouched and release all staging.
Semantic `INVALID_POLICY` returns a NULL result with line, opportunity and fragment
location. Retrying immutable input after removing a failure is supported.

## Effective fragment slices

Only nonempty SOFT_WRAP lines are analyzed. Final, HardBreak and Unicode-forced
lines publish no expansion opportunities/adjustments, retain their justified width
and use zero residual. Their overfull flag still describes width exceeding measure;
intentionally ragged short lines are not underfull.

Within an eligible line, logical runs are grouped by `measurement_fragment`.
Per-line L1/L2 subdivisions of that fragment share one opportunity and one scale.
Every final run of one measurement fragment must agree on key, face, script,
`shaping_direction`, UPEM and capabilities. Final per-line `direction` may differ after L1;
it never supplies expansion-policy identity. Visual cluster order does not affect discovery/distribution.
The original shaping identity is unchanged; direction metadata does not cause a
second bidi analysis or a separate RTL expansion algorithm.

Justification's explicit LINE_END_SUPPRESSION records identify the discarded suffix.
For an affected fragment, only the retained cluster prefix belongs to its expansion
opportunity. A wholly suppressed fragment has none. Explicit spaces remain retained.
Suppressed display bytes and provenance stay in composition, but their geometry is
never reintroduced by expansion.

The narrow private `fragment_measure` helper, shared with justification, aggregates
signed glyph advances by cluster and fragment, scales once with existing nearest,
ties-even Q31.32 arithmetic, then takes the magnitude. Suppression uses its full and
retained-prefix measurements; expansion measures the retained slice. It never sums
independently rounded glyph widths. Signed/backtracking and zero-/multiple-glyph
clusters use this same rule. The sum of effective bases is checked against
justification's effective natural advance.

Mapping origins are unioned over display bytes belonging to retained clusters:
ORIGINAL, REPLACEMENT and INSERTION are independent mask bits. Zero-display deletion
mappings supply no geometry. Origin is never guessed from logical length.

## Intrinsic caller policy

`litryn_font_expansion_policy_fn` receives lower linebreak authority, canonical
key/face/script/shaping-direction/UPEM, signed design aggregate, effective base advance
and complete origin mask. No publication index (line, measurement fragment, first
cluster or count) enters policy authority. Those indexes remain on published
opportunities. The same effective selected geometry produces equivalent policy requests
during candidate evaluation and final fixed-line replay.

The synchronous deterministic policy returns `adjustable`, `stretch_ppm` and
`shrink_ppm`. There is no built-in percentage. The policy must not mutate inputs or
reenter the active build. Nonadjustable requires both limits zero; shrink must be
strictly below 1,000,000 ppm. Stretch can use the full u32 domain if resulting
arithmetic fits. Invalid combinations are semantic refusal; arithmetic overflow is
operational `LITRYN_ERROR_LIMIT`, never saturation or clamping.

NULL policy means zero capacities. Discovery still reports effective opportunities.
Policy is called once per opportunity, including zero-residual and zero-width slices.
A zero-width slice always has zero capacity and never emits a scale adjustment.
Final/forced lines and wholly suppressed slices do not call policy.

## Capacity, distribution and exact scale

For nonnegative Q31.32 base width W and ppm P:

```text
capacity = floor(W * P / 1,000,000)
```

The portable `litryn_integer_product_ratio` uses neither floating point nor compiler
wide integers. Flooring ensures the permitted geometric ratio cannot be exceeded.
Line stretch/shrink totals are checked signed layout-unit sums.

The input is the residual **after** word-space justification. Positive requests use
stretch, negative requests use shrink. Choose A as the smaller of residual magnitude
and matching total capacity C. In logical fragment order:

```text
q_i = floor(A * cumulative_capacity_i / C)
delta_i = q_i - q_(i-1)
```

Contraction negates each delta. The aggregate equals A exactly and no fragment
exceeds its capacity. Zero deltas produce no adjustment records. W-D stays positive
because shrink ppm is below one million; W+D and every aggregate are checked.

An adjustment publishes the cluster range, fragment, base, signed delta and reduced
positive u64 rational `(W + delta) / W`. Portable Euclidean GCD canonicalizes the
ratio; for example 102/100 becomes 51/50. Denominator zero is never published.

Line records include incoming justified width/residual, both added capacities,
applied expansion, final width/residual, flags and array ranges. Independently check:

```text
final = justification.final_advance + sum(expansion deltas)
      = justification.final_advance + applied_expansion
residual = target - final                  # eligible soft line only
```

A remaining positive residual is underfull; negative is overfull. Capacity is a hard
limit. Zero residual or NULL policy leaves geometry unchanged.

## Geometry meaning

The ratio scales glyph x positions, x advances, x offsets and outlines about the
effective slice's inline start. Y geometry, glyph/font identity and logical mapping
remain unchanged. Subsequent opportunities account for earlier expansion deltas and
word-space displacements. No absolute final coordinates are encoded here.

Word-space adjustments are **additive** and remain outside that transform. An
unsuppressed U+0020 may belong to an expandable fragment while also receiving an
independent word-space displacement. Conceptually:

```text
final = expanded effective shaped geometry + existing word-space adjustments
```

It is not a scale applied to already-justified coordinates. Suppressed clusters never
belong to an expansion slice. A display-list builder preserves these
separate contributions.

## Bounds and validation

Discovery scans each eligible line's runs, retained clusters/glyphs, their mapping
associations and its spacing-adjustment slice once. Distribution is linear in
opportunities. There is no glyph-by-opportunity rescan, fragment heap object or
separate indexing allocation; only three geometrically growing result vectors.
Work counters report eligible lines, fragments/opportunities, callbacks, capacities,
adjustments, expanded clusters, glyph/mapping visits, excluded clusters and peak
opportunities. No timing contract exists.

Tests cover residual stretch/shrink, proportional-floor remainders, canonical scales,
ppm flooring/overflow, L1 fragment grouping, exact suffix rounding, explicit spaces,
RTL/mixed bidi, signed metrics, zero/multiple glyphs, varied faces/sizes/UPEM,
generated origins, failure atomicity, lower snapshots, detached source/CST, locality
and long lines. Native/Wasm fingerprints contain values and counters, never padding
or pointers. The optional pinned HarfBuzz smoke proves no additional shaping/font
scale mutation. See [VALIDATION.md](VALIDATION.md).

The allocation-free `font_expansion_internal` visitor supplies the same effective
fragment analysis to the fixed-line builder and exact paragraph candidate evaluator.
Its shared policy validation and capacity conversion also serve compact original/patch
fragment queries. Paragraph optimization optionally consumes these capacities, then
builds this ordinary fixed-line result for the chosen plan and verifies scored totals,
applied expansion and residual. See [PARAGRAPH_OPTIMIZATION.md](PARAGRAPH_OPTIMIZATION.md).

The optional [tracking layer](TRACKING.md) consumes this immutable result and any
remaining residual. It adds physical visual-neighbor separation without scaling its
deltas or changing glyphs. [Margin protrusion](MARGIN_PROTRUSION.md) then consumes
tracking's logical width, while its per-edge glyph bound still uses the expansion
ratio alone. Word-space deltas, tracking deltas and expansion scales remain separate.

Paragraph optimization optionally consumes tracking as a third bounded mechanism
after word spacing and expansion. Tracking policies see actual distributed expansion
scales on exact candidates and final replay; compact search requires an explicit
scale-independent pair certificate. Protrusion remains downstream optical metadata
and contributes no capacity or demerits. The standalone services and glyph geometry
remain immutable; see [PARAGRAPH_OPTIMIZATION.md](PARAGRAPH_OPTIMIZATION.md).

## Positioned geometry consumer

[Glyph geometry](GLYPH_GEOMETRY.md) applies the published reduced rational to
cumulative retained measurement-fragment coordinates using signed nearest/ties-even
arithmetic. Cluster and glyph advances are differences between those transformed
endpoints, preserving the complete fragment rounding domain across L1 subdivisions.
The endpoint must equal `base_advance + advance_delta`. Every emitted glyph carries
the same fragment ratio for future outline x scaling; y geometry, word-space deltas
and tracking deltas are not scaled. No renderer or outline resource is introduced.

## Document policy integration

A justified paragraph's glyph scaling (`glyph-scaling: (min:, max:)`, LANGUAGE_12 §6) is this
service's document policy, off at 100% throughout and inert in a paragraph that is not justified.
It admits only proved Latin/LTR supplied-font fragments, with source bounds that are Ratios from 98%
to 102% to 0.0001%, held as absolute ppm; the service's limits are max − desired and desired − min.
Desired glyph scaling other than 100% would scale every glyph of every line and is not built: the
source refuses it, located at the value.
It uses the existing synthetic horizontal transform and preserves font/glyph identity.
The intrinsic callback excludes slice advances and candidate identity from eligibility;
ordinary selected replay verifies it. Native outline bounds use exact product/ratio
arithmetic so large reduced scale fractions do not overflow an unnecessary intermediate
product. The generic service still has no built-in universal font policy.

The owning source contract and remaining acceptance are in
[EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md).
