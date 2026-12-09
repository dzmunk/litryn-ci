# Controlled unsafe line-boundary reconstruction

The optional private `litryn::line_reconstruct` service reconstructs one reported
unsafe physical-line boundary. It consumes the existing immutable linebreak and
lineflow handoff, reacquires caller font tokens, and publishes replacement shaping
patches. It neither selects lines nor resumes complete physical-line composition.

```
line_reconstruct -> lineflow -> linebreak -> typesetting -> core
```

`LITRYN_BUILD_LINE_RECONSTRUCT` defaults OFF and requires LINEFLOW ON explicitly.
Generic tests require neither HarfBuzz nor font files. Lower layers never depend on
reconstruction. Lineflow still performs no font lookup or shaping call.

## Request and admission

`litryn_line_reconstruct_build(allocator, request, report)` takes a borrowed
linebreak result, a value copy of its `RESHAPE_REQUIRED` lineflow report, and the
ordinary typesetting resolver/shaper callbacks and contexts. The handoff records
its originating linebreak result; a different immutable chain refuses.

Admission verifies the Paragraph, scalar/EGC boundaries, current line start, and
published legal opportunity. The line start is a Paragraph start or a previously
reusable legal boundary. No intervening mandatory separator may be crossed.
The selected boundary must have `REQUIRES_RESHAPE` safety and `UNSAFE_SHAPING`
reason. Adjacent original runs must belong to the same Paragraph/HardBreak-bounded
context. Arbitrary byte positions, safe endpoints and fabricated absent-side
requests refuse without callbacks. True Paragraph/HardBreak edges are already
shape-safe and do not require an empty reconstruction patch.

A reported SOFT_HYPHEN boundary returns `DISCRETIONARY_TEXT_REQUIRED`. Unsafe
shaping changes the shaping boundary of the **same logical text**. Soft hyphen
requires display material absent from ordinary unbroken shaping. The separate
[discretionary service](LINE_DISCRETIONARY.md) owns that transformed display-text/
provenance model. Same-text reconstruction keeps its current responsibility.

## Break safety and concat safety

`UNSAFE_TO_BREAK` remains the linebreak service's shape-safety input; it does not
change UAX #14 legality. `UNSAFE_TO_CONCAT` is a distinct generic glyph flag used
only to prove splices against unchanged shaping. Both survive on glyphs and their
logical cluster aggregates.

Each shaper emit supplies run capabilities. Only `CONCAT_SAFETY_VALID` certifies
that absence of `UNSAFE_TO_CONCAT` at an actual cluster start proves concat safety.
An absent capability is never inferred from zero flags. Both original and new
shaping must certify an interior splice. Zero-glyph output provides no interior
certificate, so reconstruction extends to an existing run/context edge.

The exact HarfBuzz 14.5.0 adapter enables
`HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT`, translates both flags, and marks the
capability. It retains `MONOTONE_CHARACTERS`, integer UPEM scaling through a
temporary sub-font, and unchanged caller font state. Generic headers contain no
backend types. The algorithm follows the strategy documented in the pinned
[HarfBuzz buffer header](https://github.com/harfbuzz/harfbuzz/blob/863d3f7787c6df18d20e4535c5906bf3eb803bd5/src/hb-buffer.h).

## Affected ranges and proof

The original shape run supplies the exact key, script, embedding level, direction,
face value ID and available context bounds. Incompatible original runs remain
separate; no typography, Unicode or bidi analysis is repeated.

Without original concat certification, replace the full affected left fragment
`max(line_start, run_start)..boundary` and right fragment `boundary..run_end`.
At a run boundary these are fragments of the two adjacent runs. Existing run or
true text edges terminate the conservative replacement without an interior splice.

With certification, walk original logical clusters outward, skipping flagged or
non-EGC candidate boundaries. Shape the left suffix with EOT and require the new
start cluster to certify its splice to unchanged prefix. Shape the right prefix
with BOT and require the new end splice to certify its join to unchanged suffix.

There is no glyph flag at a shaping buffer's endpoint. The right proof therefore
shapes an overlap through the next original cluster, rounded out to an EGC end.
It inspects the candidate **inside** that result. Only after finding an exact,
certified cluster start does it discard the whole-cluster probe suffix. RTL glyph
order is preserved when retaining the logical prefix. A merged cluster across the
candidate fails proof and extends the range.

Failed proofs extend outward iteratively. After each failed proof the minimum
affected byte extent doubles, clipped to the full affected fragment. This may
replace more than the smallest possible safe patch, but bounds repeated shaping
work instead of repeatedly reshaping every growing prefix. Original clusters are
walked once per side; loss of new-result certification immediately selects the
conservative extent. No timers, recursion, caches or ambient backend state exist.

## Context and font lifetime

BOT/EOT mean true shaping edges for this operation, including physical-line
edges. The left patch has EOT; it has BOT only when its start is the physical line
start or original text-context start. The right patch has BOT; it has EOT only at
the true context end. Font/style/script run edges alone do not set these flags.
Available surrounding Paragraph/HardBreak context remains separately supplied;
BOT/EOT do not erase pre/post context.

Every attempted range reacquires whole EGCs in logical order. Retries reacquire
their larger ranges. Each selected face ID must equal the original run's value
identity; new interchangeable tokens are allowed. A missing face returns
`FONT_UNAVAILABLE`, a different ID `FONT_IDENTITY_CHANGED`. Tokens remain valid
through that immediate shape call, including intervening resolver calls, and never
enter the result. Callbacks may not mutate inputs, reenter the operation, or retain
its emitter. The same face must supply the original positive UPEM.

## Immutable patch result

`litryn_line_reconstruct_get` exposes patches, generic glyphs and explicit logical
clusters. A patch identifies its original typesetting run, LEFT/RIGHT side, logical
UTF-8 range, owned glyph/cluster ranges, UPEM, capabilities, splice proofs and
natural advance. Both external splices are proved or replaced through established
edges; no cluster crosses the selected physical break.

Glyphs retain backend order; cluster records remain in logical order. Here a
cluster's `run` indexes the patch table, whose `original_run` reaches the unchanged
typesetting result. No glyph/source coordinates are invented:

```
replacement glyph -> replacement logical cluster -> itemization mapping -> source
```

Shared private `typesetting_shape` collection/publication validates initial and
replacement shaping alike: synchronous single emit, checked counts and narrowing,
known flags/capabilities, positive UPEM, scalar-aligned monotone clusters and complete
nonempty logical ranges. Backend arrays are copied during the call.

Natural patch advance uses existing Q31.32-inch arithmetic: sum signed design-unit
x advances, scale the fragment total once by materialized exact size/UPEM with
nearest/ties-even rounding, then take magnitude. No alternate measurement or
per-glyph rounding is introduced.

## Ownership and failures

```
reconstruction <= linebreak <= typesetting <= itemization <= typography <= authored
```

All replacement/staging storage uses the caller allocator. Destroy with
`litryn_line_reconstruct_destroy`. Source/CST may already be destroyed. Neither
backend pointers nor temporary callback arrays survive. Original results are never
mutated. Operational errors leave the complete report untouched; semantic refusal
publishes no partial result. Callback failures and rejected/malformed shaping
release staging and permit retry. Dependency-internal HarfBuzz allocations remain
outside caller allocation injection; reconstruction itself uses no SheenBidi API.

Work reports boundaries, sides, original runs, EGC/resolver and shaper calls,
clusters walked, retries, published glyphs/clusters and peak wire glyph storage.
Work depends on affected shaping plus overlap/proof attempts, never unrelated
source owners. Fixed tests cover both unrelated Paragraphs and increasing run
length with constant safe affected ranges.

## Validation and next work

Use `python3 tools/validate.py line_reconstruct`, then the normal native, header,
module, sanitizer, static-analysis and Wasm text-stack gates. Fake backends cover
conservative/optimized ranges, asymmetric retries, RTL, key boundaries, font changes,
malformed emits, allocation failure/retry and detached lifetime. Optional exact
HarfBuzz tests observe buffer flags while calling the real backend, verify concat
translation and unchanged font scale, and reconstruct with an empty test font.

[Complete composition](LINE_COMPOSITION.md) now consumes these patches and the
sibling discretionary service. Optional `left_splice_floor` bounds left expansion
at an established splice without changing actual line start/BOT. A bounded interior
floor requires authoritative old/new concat proof; failure reports
SPLICE_UNSUPPORTED. Unbounded standalone behavior remains unchanged.
No synthetic strings, justification, vertical geometry, rendering or caret policy
is implemented by this service.

[Paragraph optimization](PARAGRAPH_OPTIMIZATION.md) now uses the shared composition
engine to evaluate and replay explicit selected lines. The standalone greedy API
and same-text reconstruction responsibility remain unchanged. A selected automatic
start can be an established splice floor without being an original UAX opportunity;
that floor does not imply BOT or authorize crossing mandatory/context barriers.
