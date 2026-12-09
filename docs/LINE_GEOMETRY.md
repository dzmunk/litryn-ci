# Paragraph-local line baseline geometry

`litryn::line_geometry` is an optional private immutable derived service. Enable
`LITRYN_BUILD_LINE_GEOMETRY=ON` with MARGIN_PROTRUSION and its required lower targets.
The option defaults to OFF. Its only direct target dependency is
`litryn::margin_protrusion`; no paragraph optimizer, shaping backend, Unicode engine,
editing service, filesystem, C++ compiler or resource discovery is required.

```text
paragraph selection -> composition -> word-space justification -> font expansion
                    -> tracking -> margin protrusion -> line baseline geometry
```

Inline geometry retains the existing horizontal Q31.32 inches. Block coordinates
are signed Q31.32 inches, positive downward. Each Paragraph begins at block zero;
Paragraphs are not stacked relative to each other. These are not pixels or device
coordinates.

## Authorities and lifetime

`litryn_line_geometry_build(allocator, request, report)` consumes the ordinary
immutable margin-protrusion result. Source, tokens and CST may already be destroyed.
Both synchronous deterministic callbacks are required; there are no inferred defaults:

- `font_metrics` receives linebreak authority, key (including exact font size), face,
  script, **shaping direction**, and UPEM. It returns nonnegative design-unit ascent
  and descent magnitudes. Hosts normalize signed backend descenders externally.
- `strut` receives the Paragraph locator, logical range and base level. It returns
  nonnegative, already materialized above/below-baseline lengths with positive sum.
  The host may encode leading or line-height policy here. Litryn does not interpret
  font line-gap values.

Callbacks must not mutate lower artifacts or reenter the operation. Display-array
ordinals and backend font tokens are not font-metric authority. Font identity and
caller context provide lookup; no resolver token survives into this layer.

The result borrows protrusion and the entire lower chain, and owns only three dense
vectors: Paragraph records, line records, and fragment metric records. Destroy it
before its borrowed protrusion result. No glyphs, clusters, mappings, visual arrays
or UTF-8 bytes are copied. Both greedy and optimized completed lines are supported.

`litryn_line_geometry_measure` exposes the same vertical calculation for one
actually composed candidate before final geometry exists. The caller supplies the
borrowed composition view, physical line index, resolved paragraph strut and the
ordinary font-metric callback. The core allocates no storage, retains no pointer
and returns only scalar facts with a zero block origin. Horizontal fields are zero;
fragment count is an observation, not an owned fragment array. Final geometry still
runs the same calculation and owns its normal records. Operational failures leave
the measurement unchanged; invalid metrics/struts use the same semantic outcomes.
This permits frame-aware selection to use native heights without predicting them
from text length or browser geometry.

## Fragment grouping and arithmetic

Composition's logical run sequence groups final L1 subdivisions by increasing
`measurement_fragment`. Each group gets one font-metric callback and one record.
All subdivisions must agree on key, face, script, shaping direction, UPEM and shaping
capabilities. Final bidi level/direction may differ. Inconsistent identity or group
topology is an operational invariant error. Visual order is not traversed or recomputed.

`litryn_layout_scale_design` scales each validated nonnegative metric once using
materialized font size / UPEM and nearest, ties-to-even integer arithmetic. The
existing horizontal `litryn_layout_scale_advance` delegates to this same helper,
retaining its signed behavior. No floats, extended integer types or saturation are
used. A positive exact font size that materializes to zero yields zero scaled metrics;
the strut still gives the line positive height.

For each line, content ascent and descent are **independent maxima** of fragment
metrics. Different faces may determine each maximum. Then:

```text
above_baseline = max(strut_above, content_ascent)
below_baseline = max(strut_below, content_descent)
block_start   = paragraph_cursor
baseline      = block_start + above_baseline
block_end     = baseline + below_baseline
paragraph_cursor = block_end
```

The Paragraph's `block_extent` is its final cursor. No overlap or collapse occurs.
Adjacent baseline distance is previous below + current above. For example, a first
line with extents 8/9 and a second with 8/3 has baselines 8/25 and block extent 28
(in layout units). A 40/30 strut instead gives baselines 40/110 and extent 140.
Each Paragraph independently resets the cursor to zero.

Empty physical lines use content extents 0/0 and the complete strut. Consecutive
HardBreaks and a final empty Paragraph remain distinct positive boxes. Zero-glyph
styled fragments still request metrics. Display-only generated terminal lines use
their actual composed runs even when logical length is zero. Generated/replacement
fallback faces contribute their actual selected font metrics.

These are typographic baseline boxes, **not ink bounds**. Glyph y offsets/advances,
outline extents, horizontal expansion scales, tracking deltas and protrusion amounts
do not alter ascent/descent. Logical and optical inline advances and both protrusion
amounts are copied directly from the lower protrusion line.

## Failure and work

Negative design metrics publish `LITRYN_LINE_GEOMETRY_INVALID_METRICS`, a NULL result,
and Paragraph/line/measurement-fragment location. Negative or zero-total struts publish
`LITRYN_LINE_GEOMETRY_INVALID_STRUT` with Paragraph location. Nonapplicable diagnostic
locators are SIZE_MAX. Callback operational errors, allocation failures, invariant
failures and checked scaling/cursor overflow abort with the entire caller report
unchanged. Overflow returns `LITRYN_ERROR_LIMIT`. All staging is released; retry is safe.

Work is O(Paragraphs + physical lines + final runs), with one strut call per Paragraph
and one metrics call per line measurement fragment. No cross-Paragraph cache exists.
Counters report paragraphs, lines, callbacks, fragments, final runs examined, empty
and display-only lines, dominance (strict content dominance; ties favor strut), and
peak fragments per line. Selected-subtree results do not cause unrelated document scans.

## Downstream handoff and limits

The optional [block-flow service](BLOCK_LAYOUT.md) consumes Paragraph extent and
translates line start/baseline/end onto one continuous block axis. It keeps the
local geometry as authority for logical/optical widths and font metrics, without
inspecting glyphs or calling the strut/metrics policies again. Before/after spacing
is explicit and does not collapse. The separate [pagination service](PAGINATION.md)
partitions that continuous flow into logical content frames, preserving all spacing
and atomic line boxes. Page-local baseline coordinates are exact translations;
no metric callback or horizontal layout is repeated.
This layer does not position glyphs; glyph geometry does.

Paragraph margins/spacing, baseline grids, baseline shifts, ink bounds, vertical writing,
block placement, pagination, renderer/display lists, carets, hit testing and syntax
remain outside this service. Horizontal paragraph selection/scoring is unchanged.

## Validation

Run `python3 tools/validate.py line_geometry`. The generic suite covers explicit
strut/content maxima, mixed sizes/faces/UPEM, ties-even/zero-size scaling, empty/forced
and generated-display lines, fallback metrics, L1 identity, RTL/mixed bidi, atomic
failure/overflow, detached source, lower immutability and selected-subtree locality.
A 513-line fixture visits exactly 1,536 final runs/fragments with one strut call.
Optional HarfBuzz 14.5.0 tests obtain normalized font extents through the caller and
prove zero additional shaping and unchanged parent scale. Optimizer downstream
regressions preserve legacy, expansion-only and tracking-aware fingerprints.

The canonical geometry fingerprint is `3e92455677af9530` under GCC, Clang and
Wasm/Node. Selected-target locality gives `9e94b8eed6b44429`, eight allocator
attempts, one strut and three metric calls at each unrelated-Paragraph count.
The 513-line/1536-fragment work witness uses 25 allocator attempts. Allocation
failure injection covers all seven attempts in the multi-fragment failure fixture.

## Positioned glyph handoff

[Glyph geometry](GLYPH_GEOMETRY.md) consumes page-local baselines after block flow
and pagination have translated these local coordinates. Generic shaper +y is upward;
positioned glyph origins subtract scaled cumulative y pens/offsets from the baseline.
Nonzero y advances are retained with axis inversion. They may put glyph origins
outside a typographic line box without changing it. No glyph ink bounds, clipping,
renderer or caret semantics are inferred.
