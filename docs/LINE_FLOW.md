# Deterministic horizontal physical line flow

The private optional `litryn::lineflow` service constructs physical horizontal
lines from immutable line-break/typesetting results when existing shaping is
reusable. It owns deterministic measurement, greedy break selection, forced/empty
lines, and per-line UAX #9 L1/L2 visual ordering. It never obtains fonts or reshapes.

## Boundary and build

```text
lineflow -> linebreak -> typesetting -> itemization -> typography -> quantity
    |
    +-> pinned SheenBidi (temporary per-line bidi construction)
```

`LITRYN_BUILD_LINEFLOW` defaults OFF and requires `LITRYN_BUILD_LINEBREAK=ON`.
Inconsistent configurations fail explicitly. Core, editing, typesetting and
linebreak have no upward dependency. Generic tests require neither HarfBuzz nor
font files. The library builds with editing/tests/CLI OFF. Normal native validation
and CI enable generic lineflow; no build downloads dependencies.

`litryn_lineflow_build(allocator, request, report)` accepts only an immutable
`litryn_linebreak_result` and one positive `max_inline_advance`. The result contains
Paragraph, physical-line, final visual bidi-run, and visual cluster-reference
vectors. `litryn_lineflow_get` exposes immutable views; `litryn_lineflow_destroy`
releases owned storage. No source reading, UTF-8 decoding, itemization, fallback,
shaping callback, or glyph mutation occurs here.

## Physical unit and rounding

`litryn_layout_unit` is signed `int64_t`, **Q31.32 inches**:

```text
LITRYN_LAYOUT_ONE_INCH = 4294967296
```

`litryn_layout_from_length` validates a positive canonical absolute Length with
zero em coefficient, then multiplies its exact inch rational by 2^32. Rounding
is nearest, ties to even. A positive sub-unit value may round to zero. The full
64-bit numerator/denominator domain is supported until the rounded signed result
exceeds its range. Invalid values refuse; overflow returns `LITRYN_ERROR_LIMIT`.
Outputs remain untouched on operational errors.

Portable quotient/remainder arithmetic first separates the integral quotient,
then computes the fractional product by 64 modular doubling steps. Comparisons
against `denominator - remainder` avoid overflowing doubled remainders. The final
remainder decides nearest/even rounding. There is no floating point, DPI, wide
compiler extension, saturation, or device-coordinate policy.

`litryn_layout_scale_advance` similarly scales a checked signed design-unit total
by the materialized font size divided by positive UPEM. A contiguous fragment of
one shape run sums its glyph x advances **before rounding**, then takes the
magnitude of the scaled total. A line sums these magnitudes across intersecting
run fragments. Negative individual advances and backtracking are valid. Offsets
and y advances do not contribute. Arithmetic and signed accumulation are checked.

This is **natural shaped advance**, including ordinary and explicit spaces in
visible content. There is no trailing-space trimming/hanging, justification,
tracking, ink measurement or independent per-glyph rounding. Logical measurement
is independent of final visual order.

## Greedy selection and handoff

For each current line, consider opportunities through the next mandatory endpoint.
If the reusable mandatory endpoint fits, choose it. Otherwise choose the furthest
reusable optional boundary that fits. Do not stop at an earlier overwide prefix:
signed advances can make a later prefix fit. Reusability requires SHAPE_SAFE and
no discretionary transformation.

If none fits and a deferred legal opportunity intervenes, publish
`LITRYN_LINEFLOW_RESHAPE_REQUIRED`, no result, and a Paragraph/current-line-start/
legal-boundary diagnostic. Reasons distinguish `UNSAFE_SHAPING` from `SOFT_HYPHEN`.
Selection immediately following U+00AD requires the handoff, including at a
terminal endpoint; no visible hyphen is fabricated. An earlier safe fitting break
can be selected despite a later deferred candidate. The next line is evaluated
independently and may still require the handoff.

With no deferred opportunity and no fitting reusable boundary, consume the
**earliest reusable legal boundary** as an overfull line. There is no emergency
character breaking. Zero-advance/zero-glyph content still progresses by logical
boundaries. Semantic non-success publishes no partial lines.

Run/cluster signed prefix totals are accumulated once. A candidate's position (its run, prefix
and distance) is measured for its whole Paragraph when a segment or selection first reaches that
Paragraph, not for every opportunity at creation: an engine composing a fixed plan selects
nothing and measures none, and a search measures only the Paragraphs it searches (at 440 pages
two engines per layout measured about a million opportunities each). An overflow found while
measuring is reported by the call that reaches the Paragraph. Two temporary range-maximum
indexes select the furthest fitting candidate using signed prefix ranges within
one run and cumulative full-run widths across runs. Fixed-width radix ordering
and iterative queries avoid rescanning the remaining Paragraph after every wrap.
They retain non-monotonic prefix behavior. Storage is proportional to supplied
runs/clusters/opportunities; searches have bounded integer-tree depth. Work counters
record glyph accumulation, candidate/index queries, lines and bidi output. No
unrelated source or authored owner is inspected.

## Forced separators and empty lines

Line-break records independently preserve `terminal`, `hard_break`, and
`uax_mandatory` (the backend's actual MUSTBREAK), plus the logical separator range.
An ordinary terminal has no separator. Canonical HardBreak has both hard-break and
UAX-mandatory flags. CRLF is one separator range when present in admitted input.

Physical line ranges distinguish visible content from the consumed boundary:

- Soft wrap: visible end equals consumed boundary.
- Forced break: visible end precedes the separator; consumed boundary follows it.
- Ordinary Paragraph end: no separator is consumed.

End reasons are SOFT_WRAP, HARD_BREAK, UNICODE_FORCED_BREAK and PARAGRAPH_END.
A trailing forced separator produces an additional empty Paragraph-end line.
An existing empty Paragraph produces one empty line. One `\newline` produces
two empty lines; two produce three. Empty lines have zero advance and no bidi runs.
Separators remain in lower-layer logical text/provenance, never visual clusters.

Canonical HardBreak, literal U+2028, VT and FF are covered through the real stack.
Existing typesetting rejects unexpected bidi paragraph-class separators (including
literal CR/LF/NEL); lineflow does not broaden that admission. Physical source
LF/CRLF/CR normally become ordinary itemized whitespace, not forced logical text.
The separator metadata handles these code points if admitted by a future explicit
upstream contract; there is no synthetic bypass in production.

## Per-line bidi and visual clusters

For a Paragraph with nonempty lines, reconstruct one temporary UTF-32 sequence
from stored typesetting scalars. Only canonical HARD_BREAK is changed from logical
U+000A to analysis-only U+2028, matching typesetting. Create a SheenBidi Paragraph
with the stored base level and verify its full extent, base and every embedding
level against the immutable typesetting analysis. Mismatch is an input/invariant
failure, not permission to replace that analysis.

`SBParagraphCreateLine` applies L1/L2 to each nonempty **visible physical line**.
Copy its visual run order, logical UTF-8 ranges and final levels into independent
records. Empty lines use no dependency line object. Dependency objects are all
released before return; the pinned Unicode-18 algorithm remains the sole bidi
implementation.

Each final bidi run references existing logical shaping clusters in increasing
logical order at even levels and decreasing order at odd levels. The original
backend-order glyph arrays and logical cluster tables remain unchanged. A final
bidi-run edge strictly inside a shaping cluster yields
`UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY` with no result. A forced separator edge
inside a cluster also refuses rather than cutting that cluster.

Every wholly contained reusable cluster appears once, including zero-glyph
clusters. Cluster glyphs retain their backend order. Bidi runs can span multiple
font/script/shape runs. The provenance path remains:

```text
physical line -> visual cluster reference -> typesetting logical cluster
  -> itemization logical UTF-8 -> actual mapping pieces -> authored/source origin
```

No source offsets are copied into line records.

## Ownership and validation

```text
lineflow lifetime <= linebreak <= typesetting <= itemization <= typography <= authored
```

All Litryn result/staging allocations use the caller allocator. Source/CST may
already be destroyed. Operational failures leave the complete report unchanged;
semantic refusals return diagnostics without a partial result. Retry is supported.
SheenBidi temporary objects use its unchanged default allocator, outside caller
allocation injection. Litryn never installs global allocator/backend state.

```sh
python3 tools/validate.py lineflow
python3 tools/validate.py modules
python3 tools/validate.py headers --private --compiler gcc
python3 tools/validate.py headers --private --compiler clang
python3 tools/validate.py native
```

Tests include exact rounding/overflow, per-fragment rounding, signed non-monotonic
prefixes against an independent rescan oracle, forced/empty lines, safe/unsafe/SHY
handoffs, direct SheenBidi line witnesses, L1 cluster-cut refusal, unchanged glyph
storage, detached lifetime, allocation sweeps, and 0/100/1000 unrelated-Paragraph
work equality. Native and Wasm run the same fake-font/fake-shaper path. Existing
Unicode-18 grapheme/bidi/line-break proofs remain unchanged.

## Next work and non-goals

The separate [reconstruction service](LINE_RECONSTRUCTION.md) now consumes one
unsafe handoff and produces immutable replacement patches. Reports retain their
borrowed linebreak association so reconstruction verifies the input chain. This
does not change lineflow selection or add shaping callbacks here.

A sibling [discretionary service](LINE_DISCRETIONARY.md) handles SHY through
caller-policy display transformations. [Complete composition](LINE_COMPOSITION.md)
coordinates both siblings through the shared private `lineflow_internal` selection,
measurement and bidi engine. Standalone behavior and callback freedom are unchanged.
Composition prefers safe fits and resolves only the earliest deferred fallback,
selecting it once with its transformed width rather than running a convergence loop.

No font reacquisition, SHY insertion, dictionary hyphenation, stretch/shrink,
tracking, protrusion, extents, line height, baselines, alignment, vertical writing,
block/page geometry, rendering, caret geometry, Knuth-Plass or new source syntax
is implemented here.

[Paragraph optimization](PARAGRAPH_OPTIMIZATION.md) now uses the shared composition
engine to evaluate and replay explicit selected lines. The standalone greedy API
and same-text reconstruction responsibility remain unchanged. A selected automatic
start can be an established splice floor without being an original UAX opportunity;
that floor does not imply BOT or authorize crossing mandatory/context barriers.

The private `litryn_flow_measure_range` query exposes the existing indexed measurement
to the interactive optimizer. It validates cluster-aligned logical endpoints and uses
unchanged signed fragment sums, exact scale, ties-even rounding and magnitude. It
allocates/copies nothing and performs no bidi. Only the owning flow/composition engine
and certified optimizer implementation may consume flow internals; public greedy
selection remains unchanged.
