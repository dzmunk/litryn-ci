# Deterministic spacing and line justification

`litryn::justification` derives word-space opportunities and signed inline-advance
adjustments from immutable complete horizontal composition. It never changes
physical lines, display/logical bytes, mappings, glyph metrics or visual order.
It uses no font, shaping, Unicode, editor or rendering backend. Justification is
above composition; lower layers do not depend on it.

`LITRYN_BUILD_JUSTIFICATION` defaults OFF and requires LINE_COMPOSE ON. Invalid
configurations fail explicitly. Normal generic validation enables it; the full
optional stack can build with editing, tests, CLI and HarfBuzz OFF.

The standalone [font-expansion layer](FONT_EXPANSION.md) derives bounded synthetic horizontal
scales from immutable fixed-line justification. It consumes only residual after word
spacing, groups retained measurement fragments across final bidi runs, excludes
suppressed clusters and publishes exact rational transforms without glyph mutation.
The paragraph optimizer can explicitly consume the same capacities and owns an ordinary
final expansion child when its expansion policy is supplied. Word spacing is exhausted
first; expansion changes fit only when spacing alone is insufficient, with an explicit
caller-controlled expansion demerit multiplier. NULL policy retains previous selection,
scoring and compact-search behavior.

## Private API and lifetime

`litryn_justification_build(allocator, request, report)` accepts only composition
and an optional deterministic spacing-policy callback/context. `get` exposes
immutable line, opportunity and adjustment arrays. `destroy` releases those
caller-allocated arrays; it does not release the borrowed composition. Lifetime:

```text
justification <= composition <= linebreak <= typesetting
              <= itemization <= typography <= authored
```

Source/CST may already be destroyed. No composition arrays are duplicated and no
callback pointer or backend token is retained. Callback context must survive the
operation; callbacks must not mutate the input or reenter the active operation.
Operational errors preserve the entire caller report. Semantic INVALID_POLICY
publishes no result and identifies the offending line/cluster. All staging is
released on either failure; immutable inputs can be retried.

## Opportunities and policy

Only a whole display cluster containing exactly one U+0020 byte is a word-space
opportunity. A multi-character cluster containing SPACE remains atomic. Zero-glyph
and multiple-glyph SPACE clusters each provide one opportunity. NBSP, ZWSP, tabs
and other separators do not qualify.

ORIGINAL mappings identify real logical scalars. Their existing itemization kind
classifies ordinary collapsed prose space versus explicit `\space`. REPLACEMENT
or INSERTION mappings classify generated space, without inventing a logical item.
Generated replacements retain consumed logical ranges; insertions retain their
zero-length anchor/affinity. Provenance remains through composition mappings and
itemization, never guessed source offsets.

Policy receives line/cluster identity, origin, logical association/affinity,
resolved shape key, face value, script, final bidi level/direction, signed cluster
glyph-advance sum, UPEM and the line-end suppression flag. The borrowed composition
allows resolving the key's family/language ranges through its typography result.
It returns `adjustable` and nonnegative Q31.32-inch stretch/shrink capacities.
There is no built-in font ratio. `adjustable=false` requires zero capacities;
negative or inconsistent values are INVALID_POLICY. Missing adjustability is normal.
The policy is called in logical display-cluster order, including ragged/suppressed
spaces for inspection. Suppressed spaces always retain zero effective capacity.
A NULL policy provides zero capacity while retaining suppression and analysis.
The policy is responsible for sensible individual shrink limits.

## Line-end ordinary-space suppression

Only SOFT_WRAP lines suppress the maximal suffix of ORIGINAL ordinary-space
clusters. Explicit and generated spaces stop the suffix and are never discarded
automatically. All display bytes, clusters, glyphs and provenance remain present.

Suppression is an explicit LINE_END_SUPPRESSION adjustment per affected
`measurement_fragment`. Sum that complete fragment's signed design advances,
then recompute its sum excluding the suppressed suffix. Scale each total once
using the existing exact font size/UPEM nearest/ties-even Q31.32 rule and compare
magnitudes. Final L1 bidi run subdivision does not split the measurement fragment.
The fixed delta covers the recorded contiguous suppressed cluster range; it is
not a set of independently rounded glyph/cluster widths.

For example, with font size one layout unit and UPEM 6, a 20-unit fragment has
natural width 3. Removing a 10-unit suffix leaves width 2, a delta of -1; separately
rounding that suffix would incorrectly subtract 2. Signed backtracking metrics
can make a suppression delta positive; arithmetic remains checked throughout.

`effective_natural = composition natural + fixed suppression deltas`.
Composition remains the unchanged natural-width oracle.

## Integer capacity distribution

Nonempty SOFT_WRAP lines request `max_inline_advance - effective_natural`.
PARAGRAPH_END, HARD_BREAK and UNICODE_FORCED_BREAK lines remain ragged, with zero
requested/applied variable adjustment and zero residual. Empty lines have zero
width/opportunities and are not underfull. Opportunities/capacities on ragged lines
remain inspectable.

Checked line totals provide available stretch or shrink. Apply the smaller of
requested magnitude and available capacity. For magnitude A, total C and cumulative
capacity C_i in logical opportunity order, publish:

```text
q_i = floor(A * C_i / C)
delta_i = q_i - q_(i-1)       (negated for shrink)
```

The portable private integer-ratio helper returns exact quotient/remainder using
64 modular doubling steps, without a wide product, floating point or `__int128`.
Layout-unit materialization uses the same helper and retains its existing
nearest/ties-even result. Proportional allocation itself uses cumulative floors;
there is no extra nearest-rounding step. The final cumulative quotient is exactly
A, every delta is within capacity, and remainder assignment is deterministic.
For capacities 1,2,5 and magnitude 3, allocations are 0,1,2.

WORD_SPACE_JUSTIFICATION records attach signed advance deltas to composition
clusters. They do not modify glyph advances. Positive deltas expand inline width
magnitude equally in LTR and RTL; visual traversal cannot affect distribution.

`final_advance = effective_natural + applied_adjustment` is independently checked
against composition natural plus every published adjustment. Soft-line residual
is target minus final: positive is underfull, negative is overfull, zero is exact.
`justified` means the nonempty soft line participates in this model, including a
NULL policy with zero capacity. Ragged lines are never labelled underfull.
`composition_overfull` preserves the original flag; `overfull` describes the final
width versus measure, so permitted shrink can resolve natural overfullness.
No overflow is saturated; checked arithmetic returns an operational limit error.

## Work and validation

Discovery walks logical clusters/mapping pieces and monotonically merges ORIGINAL
spaces with the existing scalar table. No source scan, UTF-8 decode or typography
resolution occurs. Suffix recomputation visits affected fragment glyphs once;
distribution takes one pass over capacities, never one step per layout unit.
Work is linear in supplied clusters/scalars/mappings/glyphs/opportunities. No
unrelated Paragraph or source owner is inspected. Counters expose classifications,
policy calls, suppressed spaces, recomputed fragments, glyph visits, distributions,
adjustments, residual states and peak opportunities per line.

```sh
python3 tools/validate.py justification
python3 tools/validate.py lineflow
python3 tools/validate.py modules
python3 tools/validate.py native
```

Run header, sanitizer/leak, changed-C analyzer/tidy/format and existing Unicode
gates. Wasm/Node `litryn_justification_tests.js` must match native canonical value
fingerprints (no pointers, padding or machine byte order). Tests cover exact and
insufficient stretch/shrink, 1/2/5 capacities, remainders, fragment/L1 rounding,
explicit/generated spaces, RTL/mixed bidi, zero/multiple glyphs, atomic clusters,
reconstructed/discretionary inputs, immutable arrays, detached source/CST, all
allocation failures/retries, long linear lines and 0/100/1000 unrelated Paragraphs.

## Downstream work

Physical lines come from paragraph selection; a direct library caller may supply
`litryn_line_compose_build` output. Effective natural width, stretch,
shrink and residual feasibility feed [paragraph optimization](PARAGRAPH_OPTIMIZATION.md).
The shared private analyzer accepts candidate composition views, and spacing requests
identify lower linebreak authority, logical line ranges and line-local clusters.
It uses exactly the same classification/suppression/capacity rules during scoring
and final replay. Ordinary justification remains a derived fixed-line service.
Audited Liang resources and bounded synthetic expansion are implemented independently.

## Intrinsic capacities during interactive optimization

The ordinary spacing policy remains final authority and is called for every discovered
space, including suppressed spaces. It may reject a candidate or fail operationally;
suppression discards only numerical capacity, never this policy validation.

The optional intrinsic callback certifies only fast-indexed ORIGINAL spaces. Its
`unsuppressed_valid` certificate guarantees successful, valid, capacity-equivalent
ordinary results for every candidate identity. Its separate `suppressed_valid`
certificate guarantees successful valid ordinary results while suppressed; no numerical
suppressed capacity is needed. Either guarantee may be withheld per space. A candidate
requiring an uncertified state receives exact evaluation, preserving line-dependent
policy, semantic refusal and operational failure. Withholding unsuppressed certification
requires a zero capacity value and does not withhold suppressed certification.

Candidate capacity/certificate prefixes require one intrinsic call per eligible
original space. Selected fast unsuppressed opportunities are checked individually
against cached capacities; ordinary final justification validates selected suppressed
states. Exact/transformed opportunities, including generated REPLACEMENT/INSERTION
spaces, use ordinary policy exclusively and never require intrinsic replay support.
NULL ordinary policy means zero capacity without callback failures; absent intrinsic
policy with non-NULL ordinary policy gives exact fallback. No glyph metrics change.

## Positioned geometry consumer

[Glyph geometry](GLYPH_GEOMETRY.md) indexes the published suppression and word-space
adjustments once. It validates retained-prefix/suppressed-suffix fragment topology
and retained-minus-full magnitude against each suppression delta. Suppressed
clusters emit no glyphs; the negative suppression delta is not applied twice.
Word-space deltas enter the physical cluster pen additively, after the expanded
shape contribution, without scaling. Effective natural width plus word-space deltas
must reproduce the ordinary justification result exactly. Desired word spacing (LANGUAGE_12 §6) is
not an adjustment of this service: composition sets it on every word space but a suppressed one,
in every line's natural width (`desired_advance`, line_compose.h `litryn_desired_line`), and the
policy's capacities are measured from it; glyph geometry keeps it as each space's
`desired_word_space`, apart from `word_space_delta`.

## Document policy integration

The optional `fitting` callback receives an operation-local composed line and its
proved suppression interval. It returns stable nonnegative physical edge allowances
and whether soft lines fit both edges. Composition body measure is unchanged;
`target_advance` becomes body plus both allowances for soft justified lines, or plus
the native base-direction start allowance for ragged lines. New immutable line fields
retain fitting presence, both-edge status and allowances through replay. NULL fitting
preserves the original target and independent arithmetic oracles. No geometry is
translated in justification.

The owning source/profile contract and remaining acceptance are in
[EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md).
