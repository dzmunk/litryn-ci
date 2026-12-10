# Page-local positioned text geometry

`litryn::glyph_geometry` is an optional private immutable service above
`litryn::pagination`, its only direct target dependency. Enable
`LITRYN_BUILD_GLYPH_GEOMETRY=ON` (default OFF), PAGINATION and the required lower
stack. The request borrows either one uniform pagination result or one checked finite
frame-thread flow; there are no callbacks or font resource tokens. Destroy geometry
before its placement owner. Source, tokens and CST may
already be destroyed.

```text
paragraph selection → composition → word-space justification → font expansion
→ tracking → margin protrusion → line baseline geometry → block flow → pagination
→ page-local glyph geometry → owned platform-neutral text display list
```

## Coordinates and authority

Positions are signed Q31.32 **inches**, with each page's origin zero, +x physical
right and +y down. They are not pixels or device coordinates. Generic shaper design
coordinates are +x right and +y up, matching the unchanged HarfBuzz adapter. Only
this geometry layer inverts y. Font size/UPEM use the shared nearest/ties-even
integer materialization; positive semantic sizes may round to zero.

The input chain is retrieved through published views. Explicit line identities and
counts are checked at every placement/derived-result boundary. Pagination lines
resolve through block-layout `input_line`, line-geometry `input_line`, and the
physical composition line. Page baselines must equal exact lower translations.
No shaping, font resolution, bidi, break selection, microtype policy, metric/strut
query or pagination callback runs.

## Fragment rounding and suppression

Logical final runs are grouped by increasing `measurement_fragment`. L1 subdivisions
must agree on key, face, script, shaping direction, UPEM and capabilities. Final
level/direction can differ. A fragment remains one rounding domain.

Published line-end suppression ranges are indexed once. They must form one retained
cluster prefix followed by a suppressed suffix per fragment. Their signed delta
must equal retained magnitude minus full magnitude, using aggregate design sums
and one scale per magnitude. No UTF-8 whitespace classification is repeated.
Suppressed clusters retain output records with zero shaped/additive geometry and
no glyph records. The negative suppression delta is **not** applied a second time.

For retained logical clusters, let D_i be their cumulative signed design x sum.
Materialize S_i = scale_design(D_i). Let orientation be -1 if the final S is
negative, otherwise +1. Set U_i = orientation × S_i, so the endpoint is the
established nonnegative fragment width. Intermediate values may backtrack.

A selected expansion adjustment supplies its exact reduced positive n/d; otherwise
use 1/1. Its range must match the entire retained slice, with no overlap. Transform
E_i = ties_even(U_i × n/d). The endpoint must equal base_advance + advance_delta
exactly. Cluster shape contribution is E_i - E_(i-1), **not** an independently
rounded cluster width. This also applies across final bidi run subdivisions.
The reusable `litryn_layout_scale_ratio` handles signed values and full u64 ratios
without float, double, wide-integer extensions or saturation.

## Physical placement and glyph pens

Visit final `composition.visual_clusters` in physical LEFT-to-RIGHT order. Starting
at the declared line origin (zero unless `logical_start` is set), each record obeys:

```text
cluster.inline_start = pen
cluster.inline_end   = pen
                     + expanded shaped cluster contribution
                     + word-space delta
                     + tracking delta
pen = cluster.inline_end
```

Word-space deltas are attached to their published clusters and are never scaled.
Tracking deltas apply after the published physical LEFT cluster; the corresponding
ordinary opportunity and immediate effective visual neighbor must agree. Suppressed
or empty display barriers cannot be crossed. Duplicate deltas are rejected.
Signed shape contributions and negative tracking may move the pen backward; no
monotonicity, overlap prevention or clipping is imposed.

For a glyph, D is its logical cluster's design prefix, P its backend-order x pen
inside that cluster, and O its x offset. Apply the same fragment transform to
D + P + O, subtract the transformed cluster start, and add cluster.inline_start.
Its inline advance is the difference of transformed pen endpoints before/after
its x advance. Offsets affect origins only. Backend glyph order within each cluster
is retained, including multi-glyph clusters and ligatures.

Vertical pens follow the fragment's retained glyph storage in backend order,
independently of logical/visual cluster traversal. With cumulative design y pen Y:

```text
glyph.block_origin  = page_line.baseline - scale_design(Y + y_offset)
glyph.block_advance = scale_design(Y) - scale_design(Y + y_advance)
```

Horizontal expansion never affects y. Glyph origins may lie outside typographic
line boxes; those boxes are not resized. No ink bounds are inferred.

## Replay equations

All equations are exact, with checked signed arithmetic:

```text
effective natural + word-space deltas = justification.final_advance
justification.final_advance + expansion deltas = expansion.final_advance
expansion.final_advance + tracking deltas = tracking.final_advance
final physical pen = tracking.final_advance
```

Without an explicit fitting policy, changing only protrusion leaves positions unchanged. Logical/optical widths
and allowances are copied onto the output line for future optical alignment.
Changing page capacity affects page ownership and baseline-relative block positions,
never inline positions. Blank pages emit no text. Empty physical lines retain their
baselines with no clusters/glyphs. Display-only, replacement and fallback-face glyphs
use the same positioning rules as original glyphs.

## Output, lifetime and complexity

The view publishes pages, lines, visual clusters and effective glyphs. Stable indexes
reach lower pagination/composition records and provenance; bytes, mappings and font
data are borrowed, never copied. Each glyph carries its ID, face, page/line/cluster,
origin, signed advances and exact horizontal outline scale.

Result, page, line, cluster and glyph arrays are pre-sized; glyph storage reserves
the safe composed maximum. One temporary dense cluster index holds suppression,
expansion, additive deltas and cumulative fragment facts. It is released before
publication. Normal nonempty construction uses six allocations. Work is linear in
pages + lines + final runs + clusters + glyphs + published adjustments; no per-glyph
scan of the adjustment arrays occurs.

All allocation, arithmetic and invariant failures preserve the caller report
byte-for-byte. Invalid lower topology is INVALID_ARGUMENT; representational overflow
is LIMIT. No partially positioned result survives.

## Validation and downstream contract

Run `python3 tools/validate.py glyph_geometry`. An independent small-integer oracle
checks every intermediate cluster/glyph position without production scaling helpers.
Tests cover signed/backtracking and zero/multiple glyphs, RTL/mixed bidi, L1 splits,
suppression, expansion/contraction, additive tracking, x/y offsets and advances,
generated/replacement/fallback material, source detachment, corrupted lower records,
all allocation failure/retry points and page-capacity differentials. Optical-only
changes preserve positions. Optimizer value fingerprints remain unchanged.

The long fixture positions 4096 lines, 12288 clusters and 24576 glyphs on 1024 pages
with six allocations. Selected-subtree locality is identical with 0/100/1000 unrelated
Paragraphs. Canonical fingerprints serialize fields rather than padding/pointers
and must match GCC, Clang and Wasm/Node. Optional pinned HarfBuzz 14.5.0 LTR/RTL
checks use its returned positions in the independent oracle and verify no new shape
calls or parent-font scale changes.

The [text display service](TEXT_DISPLAY.md) captures page, glyph ID, face, origin
and horizontal scale without replaying bidi or layout. Its resource bundle owns the
matching font bytes; the SVG adapter scales outline x around the positioned origin
and converts upward outline y to downward page y exactly once. Captured lines include
the pagination chain's page-local block start/end as well as baseline; downstream
[component inspection](NATIVE_INSPECTION.md) uses those typographic intervals alongside
separately prepared outline hulls.
This service defines no drawing command ABI, paint, clip, z-order, resource table,
serialization, device backend, ink bounds, hit testing, caret geometry, page margins,
alignment, widow/orphan policy or source syntax.

## Body-local versus paper-local geometry

This owner remains content/body-local. Source-authored margins are applied once to
owned copies by text_display, including glyph origins, cluster endpoints and line
block coordinates. Advances, optical allowances, metrics and lower mappings are never
translated. Fixed paper/body metadata is a separate detached fact; overflow is not
clipped or scaled. See [PAGE_LAYOUT](PAGE_LAYOUT.md).

## Opt-in logical start placement

`litryn_glyph_geometry_request.logical_start` defaults to false. When true, native
Paragraph base level selects a physical origin of zero for LTR and composition measure
minus final logical advance for RTL. The immutable line's new `inline_origin` is a
position, independent of logical/optical advances. Glyphs and cells start from the same
origin; fragment scales and additive deltas are unchanged. Display capture adds body-left
once to copied positions, including this field. False requests retain zero origin.
Logical-start alone does not consume protrusion allowances. An explicit lower
justification fitting record separately activates optical origin placement. For a
soft justified line, origin = -P_left; for ragged LTR it is -P_left, and for ragged
RTL it is body measure - logical final advance + P_right. Empty lines keep origin zero.
The consumer checks fitting allowances against the final protrusion owner before
placing any glyph/cell. Advances and exact horizontal scales remain untranslated.
The lower composition retains body measure; justification retains the fitting target.
See [EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md#optical-fitting-decision).

## Finite frame-thread geometry

The private `flow` request is mutually exclusive with uniform `pagination`. A
width-mismatched assessment refuses before allocation. A composer may instead
supply a selected finite-flow plan, checked against final native geometry before
this owner consumes it. Its exact placed prefix
emits in authored page order, then the frame's page-tree paint position and ascending column
order. Each
line retains its original block/composition identity; page paint order never
becomes story reading order. Blank authored pages remain present. Overset lines
emit no glyphs or invented coordinates and remain in the borrowed flow result.

The complete lower run/cluster/adjustment topology is checked even when a suffix
is unplaced. Placed line measures, column boxes, vertical metric differences and
source identities must agree. The column left is added once after native bidi/
optical alignment; page-local baselines come from the checked flow. Advances and
fragment rounding stay unchanged. These facts do not grant editing authority.

The graph bounds frame ordering to 512 entries. A temporary frame index orders
those identities; no glyph sorting or reshaping occurs. Both cluster and glyph
storage retain their composed capacities for exact allocator cleanup even when
only a prefix is emitted. Display capture owns a detached source-order permutation and per-page boxes for
this route.
