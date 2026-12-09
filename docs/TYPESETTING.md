# Unicode, font fallback and shaping

The private optional `litryn_typesetting` archive consumes immutable semantic
[Paragraph itemization](TEXT_ITEMIZATION.md). It provides a complete generic path:

~~~text
itemization logical UTF-8
  -> one scalar decode per Paragraph
  -> extended graphemes / paragraph bidi levels / script runs
  -> shape-value compatibility
  -> caller font fallback once per extended grapheme
  -> compatible logical shape runs
  -> generic shaper callback
  -> validated glyphs and explicit logical shaping clusters
~~~

It never reads source, syntax, authored fragments, EditorView or browser text to
reconstruct content. Itemization owns whitespace, escapes, ordinary/explicit spaces,
HardBreak and provenance. No normalization, font discovery, line breaking, final
line visual ordering, geometry, rendering or caret policy is implemented here.
The next consumer is the optional [line-break opportunity service](LINE_BREAKING.md).
It consumes stored scalars/EGCs/clusters without rerunning this service. Physical
line selection and per-line bidi ordering now belong to [lineflow](LINE_FLOW.md);
a separate [reconstruction service](LINE_RECONSTRUCTION.md) handles one unsafe
physical boundary without changing those lower-layer results.

## Targets and Unicode compatibility

~~~text
litryn_typesetting_harfbuzz -> litryn_typesetting -> litryn_core
                |                    |      |
        optional HarfBuzz       SheenBidi  utf8proc <- litryn_editing
~~~

`LITRYN_BUILD_TYPESETTING` and `LITRYN_BUILD_HARFBUZZ_ADAPTER` both default OFF.
The adapter requires typesetting explicitly; an inconsistent configuration fails.
Core has no third-party dependency. Typesetting can build with editing OFF and
never calls editing. Tests for the new layer only exist when its target exists.
Litryn remains C17. Generic builds use committed Unicode C tables and require no
C++ compiler. Only the optional vendored HarfBuzz provider enables C++ for its
upstream library. Neither provider downloads anything during configure/build.
A separate opt-in dependency-maintenance script uses the retained SheenBidi C++
generator; ordinary Unicode builds use committed C tables.

**Litryn Unicode generation: 18.0.0**. Every Unicode-sensitive production
dependency in a build targets this generation:

| Consumer | Dependency | Exact upstream commit |
| --- | --- | --- |
| Graphemes (editing and typesetting) | utf8proc 2.12.0 | `79cdd5ab40c79afa559f689ffc13b76812dee1ac` |
| UAX #9 and #24 | SheenBidi 3.0.0 + Litryn Unicode-18 data/runtime patch | `cfe430e7375a7845b679adae9d51dac6deaa8858` |
| Optional shaping adapter | HarfBuzz 14.5.0 | `863d3f7787c6df18d20e4535c5906bf3eb803bd5` |

SheenBidi's retained C unity runtime and notices are under
[dependencies/sheenbidi](../dependencies/sheenbidi/README.md). `modules` checks its
file hashes and the final UCD input hashes. Upstream SheenBidi remains version
3.0.0 (originally Unicode 17); Litryn regenerates its bidi/category/bracket/mirror/
script tables from final Unicode 18 data and appends Jurc, Pcun and Seal script
identities/tag conversion. See its [patch manifest](../dependencies/sheenbidi/LITRYN_PATCHES.md).
UAX #29 revision 49 and UAX #9 revision 52 conformance use final Unicode 18 corpora.
HarfBuzz is optional and exactly pinned. Adapter ON defaults to
`LITRYN_HARFBUZZ_PROVIDER=vendored`, building the unmodified upstream snapshot in
[dependencies/harfbuzz](../dependencies/harfbuzz/LITRYN_PROVENANCE.md) offline.
The optional `system` provider requires exactly `harfbuzz=14.5.0` through pkg-config.
Unknown providers fail configuration. Compile-time and runtime version guards
remain authoritative for both providers; no other release is substituted.
A Unicode upgrade must coordinate all three dependencies, notices/manifests,
conformance data, typesetting fixtures and editing Unicode fixtures.

## HarfBuzz build isolation

The full unmodified 14.5.0 commit snapshot and per-file hashes are committed under
`dependencies/harfbuzz`. Litryn-owned `cmake/harfbuzz/CMakeLists.txt` invokes the
upstream multi-source CMake library build in a separate directory scope. A private
`litryn_harfbuzz_dependency` interface connects either provider to the adapter;
generic typesetting and every downstream layout target remain backend-neutral.
No fetch, generated amalgamation, global compiler flags or upstream installation
is involved. Litryn stays C17; only vendored-adapter configurations enable C++.

The shaping library retains font/face/buffer/shape APIs, glyph flags, monotone
clusters and BOT/EOT. Utilities, subset/raster/vector/GPU libraries and demos,
Cairo, FreeType, Graphite2, GLib/GObject, ICU, CoreText, Uniscribe/GDI/DirectWrite
and introspection are disabled. Upstream's CMake frontend defines no tests,
documentation or benchmark targets. Python/pkg-config discovery is disabled in
this scope. A parent `freetype` target is rejected because this upstream frontend
would otherwise enable FreeType implicitly. Upstream headers are system includes
for Litryn warning checks; upstream source is not formatted or tidied by Litryn.

An upgrade is an explicit pin/provenance/Unicode compatibility change, never an
automatic latest-version update. Revalidate generic publication, cluster
monotonicity, BOT/EOT, UNSAFE_TO_BREAK, UNSAFE_TO_CONCAT and its capability,
reconstruction, discretionary transformation, composition, optimizer evaluation
and replay, and native/Wasm determinism. Keep the exact compile/runtime guards.

## Paragraph analysis

`AUTO`, `LTR` and `RTL` are operation policies, not source properties. AUTO uses
UAX #9 with default LTR for no-strong text. Explicit directions use base levels
0 and 1. Paragraph/scalar/run records retain exact resolved levels: parity gives
direction, but levels 0/2 or 1/3 cannot coalesce.

Only temporary bidi UTF-32 scratch substitutes itemization HARD_BREAK U+000A with
U+2028 LINE SEPARATOR. The scalar record, itemization buffer and source continue
to identify U+000A. This keeps one semantic Paragraph's base-direction and
embedding/isolate scope. HardBreak requests no font, produces no glyph, and ends
shaping context. Consecutive breaks remain distinct.

Other bidi paragraph-separator-class scalars refuse, including a terminal separator.
The returned SheenBidi paragraph extent is also checked against the entire input.
No dependency paragraph prefix is silently treated as complete. No production SheenBidi line
API is called (the isolated conformance probe tests official L1/L2 expectations); [lineflow](LINE_FLOW.md) owns UAX #9 L1/L2 ordering for selected physical lines.

Script analysis uses SheenBidi's UAX #24 locator on the real logical scalar sequence,
not the bidi substitution. Stored scripts are four literal ISO 15924 tag bytes
obtained through the dependency's tag conversion API, independent of enum values
and host endianness. Common/Inherited resolution belongs to that dependency.

utf8proc's stateful scalar-pair API supplies extended grapheme boundaries without
normalization. EGCs govern fallback atomicity and compatibility validation. They
are neither shaping clusters nor source caret stops. A grapheme crossing distinct
shape keys refuses `MIXED_STYLE_GRAPHEME`; one crossing incompatible exact levels
or resolved scripts refuses `UNSUPPORTED_CLUSTER_BOUNDARY`.

## Shape keys and font policy

A key contains requested family bytes, exact absolute font size, language bytes,
weight and style. Exact quantity equality is used; there is no floating point or
rounding. Context/provenance identity, fragment identity and source
mapping do not participate. Thus `f\style{i}` can be one ligature-capable call,
and `e\style{́}` can stay one grapheme. Actual weight/style/size/family/language
changes inside a grapheme refuse rather than splitting it.

The caller's resolver receives the whole EGC's UTF-8, scalar analysis and shape
key, once per non-HardBreak EGC in logical order. It returns FOUND with a plain
font face value ID and an operation-only backend token, or NO_FACE. Litryn never
searches fonts or parses files. Face identity must account for any instance or
variation differences relevant to shaping; a pointer cast is not a valid identity
policy. Equal IDs promise interchangeable backend tokens.

Adjacent EGCs coalesce only with the same Paragraph, exact level, resolved script,
shape key and face ID, without HardBreak. Results stay in logical Paragraph/run
order. The resolver owns fallback policy; no per-scalar fallback can split an EGC.

## Generic shaper and publication

`src/typesetting.h` contains no backend types. A shaper receives continuous input
bytes, run and Paragraph/HardBreak-bounded context ranges, key, ISO tag, language,
level/parity direction, face ID and borrowed token. Beginning/end flags indicate
true text edges for this operation, including selected physical-line edges in
reconstruction, never ordinary style/font/script splits. Available pre/post context
is independent of these flags. Original runs retain their context bounds as values.

The shaper emits exactly once synchronously, including for zero glyphs. The emitter
copies wire values; no callback array survives. Input clusters are run-relative
UTF-8 byte starts, nondecreasing in LTR and nonincreasing in RTL glyph order. The
smallest start must be zero. Each must be a scalar boundary within the run. Counts,
IDs, signed metrics, flags, UPEM and monotonicity are checked before publication.
An ignored emitter operational error still fails the operation.

Glyph IDs are unsigned 32-bit; advances/offsets are signed 32-bit integer design
units with a positive unsigned units-per-em on each run. Wire metrics are wider
so invalid narrowing is detectable. There are no pixels, DPI, float points or
layout-coordinate conversions. Layout combines exact size/UPEM with these
integer metrics at its own documented rounding boundary.

The result owns dense vectors for Paragraphs, scalars, EGCs, shape runs, glyphs
and clusters. It preserves backend glyph order within each run. Cluster records
are instead normalized into increasing logical byte ranges; each glyph points to
one explicit cluster record. Multiple glyphs may share a cluster, and a cluster
may span multiple provenance regions or EGCs. A zero-glyph run has one full-range
cluster with zero glyphs. Generic UNSAFE_TO_BREAK flags survive on glyphs and their
cluster aggregate; this is shape-safety metadata, not a line-break decision.
UNSAFE_TO_CONCAT is independently retained. Each emit also reports capabilities;
only CONCAT_SAFETY_VALID makes absence of the concat flag a splice certificate.
The private typesetting_shape helper shares strict emit validation and cluster
validation and a coordinate-neutral cluster iterator with reconstruction and
[discretionary shaping](LINE_DISCRETIONARY.md), without exposing typesetting storage.
Callbacks explicitly identify ITEMIZATION or DISPLAY byte domains. Display font
requests carry display scalar records; persistent logical typesetting records are
unchanged. Ordered, valid UTF-8 pre/post slices can extend a shaping buffer context
without pretending generated bytes belong to itemization. The exact HarfBuzz
adapter copies only its five-scalar context windows; no full-context flattening
or SHY policy enters the backend.

~~~text
glyph -> cluster -> itemization logical UTF-8 range
                 -> overlapping itemization mappings -> real authored/source origins
~~~

No glyph record carries a guessed source offset. No glyph array is sorted/reversed
to manufacture logical order. Bidi runs, script runs, EGCs, shape runs, shaping
clusters and source mappings remain distinct concepts.

## Ownership, failures and bounds

~~~text
typesetting result lifetime <= itemization <= typography <= authored result
~~~

Source, token stream and CST may already be destroyed before shaping. Results
retain no source cursor, temporary UTF-32 buffer, dependency object, iterator,
utf8proc state, backend token or HarfBuzz font/buffer pointer. Key text ranges refer
to the borrowed typography string pool, not temporary strings.

All Litryn staging/result storage uses the caller allocator. SheenBidi's unchanged
default allocator owns its own temporary objects: its normal algorithm/locator
constructors have no per-object allocator argument. Litryn **never calls
SBAllocatorSetDefault**. Those allocations cannot be injected through the Litryn
allocator sweep; creation failure is handled as operational out-of-memory. The
optional HarfBuzz objects likewise use HarfBuzz's allocator. No Litryn mutable global
allocator, backend or callback state exists.

Inputs and callback contexts remain immutable/alive during the operation. Tokens
remain valid through their pending shape call, including intervening resolver
calls. Callbacks may not mutate/reenter this operation or retain an emitter/sink.
Independent operations have no shared Litryn state.

Operational failures leave the entire report untouched and free staging. Semantic
refusal returns a report with no result and a Paragraph/logical location. Outcomes
include mixed style, incompatible cluster boundary, unexpected bidi paragraph
boundary, font unavailable, shaper rejected and invalid shaper output. Prior pending
runs are validated before refusing a later EGC. No partial result is published;
retry uses the same immutable inputs.

Vector arithmetic is checked. Paragraph analysis additionally caps scalar count at
`min(UINT32_MAX, (SIZE_MAX - 65536) / 256)` to bound pinned dependency scratch-size
arithmetic conservatively; exceeding it is an operational LIMIT, never truncation.
Work is O(selected itemization/scalars plus backend output), excluding caller font
policy/backend work. Counters separate bytes, scalars, EGCs, bidi/script runs,
fallback/shape calls, output glyphs/clusters and peak Paragraph scalars. No unrelated
source/owner scan, typography rerun or complete-source copy occurs.

## HarfBuzz adapter

`typesetting_harfbuzz.c` is a separate optional adapter. The token is a borrowed
`hb_font_t *`. Each call creates a temporary sub-font, checks positive face UPEM,
sets only the sub-font's scale to UPEM/UPEM, and destroys it before return. Caller
font scale/variations are never mutated.

The buffer uses real itemization UTF-8 plus available context, explicit direction,
ISO script and language, default features, and explicitly
`HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS`. Input clusters are relabeled to
run-relative byte starts before shaping. BOT/EOT are used only for true context
edges. Generic publication translates to global logical offsets, retains backend
order, and maps both UNSAFE_TO_BREAK and UNSAFE_TO_CONCAT without exposing
HarfBuzz enums. Every call enables PRODUCE_UNSAFE_TO_CONCAT and emits the generic
CONCAT_SAFETY_VALID capability.

## Validation

Normal `python3 tools/validate.py native` enables generic typesetting with HarfBuzz
OFF. `python3 tools/validate.py typesetting` is the focused loop. Deterministic fake
callbacks cover logical/RTL order, EGC atomicity, value-key coalescing, refusals,
malformed output, allocation failures/retry, detached inputs and locality. Existing
Unicode-18 grapheme conformance remains a separate pinned-dependency proof.

The optional `litryn.typesetting_harfbuzz` smoke uses an empty face, not a system
font. `python3 tools/validate.py harfbuzz` builds the vendored provider and runs
version/trace, reconstruction, discretionary, composition and optimizer tests.
Normal generic validation keeps the adapter OFF. See [VALIDATION.md](VALIDATION.md)
for configuration gates.

[Complete composition](LINE_COMPOSITION.md) now copies selected initial and patched
shaping into a final display-coordinate domain. Logical bidi/scalar authority and
this result remain immutable; generated bytes map through explicit logical anchors
and ranges. Justification consumes that complete horizontal display artifact.

[Automatic hyphenation](HYPHENATION.md), through the linebreak result, reuses these
stored EGC/scalar records and authoritative item contexts. It neither segments nor
shapes again. Equal language values coalesce across fonts, shaping keys, scripts and
bidi levels; candidates remain in logical order. No new Unicode dependency is added.
