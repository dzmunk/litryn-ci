# Language-aware automatic hyphenation discovery

`litryn::hyphenation` discovers additional discretionary break anchors from immutable
`litryn_linebreak_result`. `LITRYN_BUILD_HYPHENATION` defaults OFF and requires
LINEBREAK ON; inconsistent options fail configuration. Its only target dependency
is `litryn::linebreak`. Core, editing, greedy lineflow, composition and justification
do not depend on it. No dictionary, Unicode library, font, OS or network service is
required by the generic implementation.

## Authority and spans

Itemization logical UTF-8 remains the text authority. The service uses stored
Unicode-18 typesetting EGC/scalar records without decoding or segmenting again.
For every EGC, its first scalar's itemization context supplies resolved typography
language; typesetting has already rejected mixed language/style inside one EGC.
Language values compare normalized bytes, with identical pool ranges as a fast path.
Different context/provenance identities with equal language contents coalesce.

A provider span is maximal within one semantic Paragraph and one language value.
Semantic HardBreak is a barrier and is not included in a span. Font, size, weight,
style, script, bidi level, shape run and source-fragment boundaries do not
split it. Authored U+00AD does not split it. Empty Paragraphs and HardBreak-only
Paragraphs have zero spans and zero provider calls. Literal Unicode controls do not
introduce an additional word model here: provider word recognition remains explicit.

## Provider contract

`litryn_hyphenation_discover(allocator, request, report)` requires a linebreak result
and synchronous provider/context. Each nonempty language span generates one call.
The request supplies Paragraph, global logical byte start/length, normalized
language bytes, whole immutable itemization UTF-8, scalar/EGC ranges and an
operation-local typesetting view. Providers should restrict work to that span.
No source, CST or composition display input is exposed.

The provider owns language-specific word recognition, dictionary/pattern lookup,
case/normalization policy, minima, exceptions and compounds. It emits only values:

```text
word logical start, word logical length, candidate logical boundary
```

Coordinates are result-global itemization UTF-8, never source positions. Emission
is synchronous; request/view/sink/callback pointers must not be retained. No
provider-owned array is retained or trusted after return. The provider reports
`available`: false with zero emissions is normal and analysis continues. An
available language may also emit nothing. Provider operational errors propagate.

Every emitted word is nonempty and contained in its span. Checked range arithmetic
precedes access; word start/end and candidate must be existing EGC boundaries,
with `word_start < candidate < word_end`. Candidates for an identical word are
strictly increasing. A successive different word starts at or after the previous
word end. Duplicate, decreasing, overlapping and out-of-span output refuses the
whole operation. Litryn does not sort, repair, infer minima or segment words.

An emission matching an existing UAX #14 opportunity is suppressed. Authored SHY
therefore wins its duplicate without preventing other automatic candidates in the
same word; the product's provider goes further and drops every automatic candidate in a word
holding one ([EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md#generated-marks-and-editing)). Ordering is still validated for suppressed emissions, and emitting even
a suppressed candidate while reporting unavailable is invalid.

## Output and failure

The immutable result owns dense span and candidate arrays and borrows:

```text
hyphenation <= linebreak <= typesetting <= itemization <= typography <= authored
```

Source/CST/token storage may already be destroyed. Style language ranges borrow the
first equal supplier in typography's string pool. Styles retain provider availability,
scalar/EGC ranges and candidate ranges. Each candidate retains Paragraph, span,
whole-word range and break anchor. This preserves context for a future spelling
transformation. No pointer to caller callback storage survives.

READY publishes the complete result. INVALID_PROVIDER_OUTPUT publishes no result
and identifies Paragraph/span/word/boundary. Invalid semantic emissions are latched;
the emitter returns OK thereafter so the provider can finish synchronously. Emitter
allocation failures are independently latched and cannot be hidden by a provider
ignoring their return code. Operational failure leaves the caller report byte-for-byte
unchanged; all staging is destroyed. The allocator context lives through destruction.

A candidate authorizes a future discretionary break. It is not an ordinary UAX
opportunity, a shape-safety certificate, a selected line or a prescribed visible
hyphen. No U+2010/U+002D or other display material is chosen. The original linebreak
arrays and greedy lineflow/composition/justification behavior remain unchanged.

## Work and validation

Style discovery visits each supplied EGC once and compares language values by content
when needed. Candidate topology uses the previous emission, not scans of prior
candidates. EGC checks use bounded binary lookup; repeated word endpoints are cached.
Base-break duplicate lookup advances one monotone cursor per Paragraph. Work is
O(EGCs plus language-byte comparisons plus emissions times log(span EGCs) plus base
opportunities visited), excluding provider work. There is no source/document scan.
Counters expose visits, comparisons, availability, emissions, published/suppressed
candidates, validation failures and peak emissions per span.

```sh
python3 tools/validate.py hyphenation
python3 tools/validate.py modules
python3 tools/validate.py headers --private --compiler gcc
python3 tools/validate.py headers --private --compiler clang
python3 tools/validate.py native
```

Normal native/CI validation enables HYPHENATION alongside the generic horizontal
stack, with HarfBuzz OFF. Also retain standalone hyphenation with editing/tests/CLI
OFF and reject HYPHENATION ON with LINEBREAK OFF. Run caller allocation injection,
sanitizers/leaks, changed-C tidy/analyzer/format, existing Unicode probes, and
Wasm/Node `litryn_hyphenation_tests.js`. Compare canonical value fingerprints with
native GCC/Clang; they include spans, language ranges, candidates and work counters.

Fake providers cover style/font/equal-language provenance transparency, language and
HardBreak barriers, empty/multiple Paragraphs, RTL, combining/emoji EGCs, malformed
ranges/order/availability, UAX/SHY collisions, immutable lower arrays, detached
source/CST, failure/retry, 0/100/1000 unrelated Paragraphs and long same-language spans.
No external language patterns are needed for these tests.

## Resource boundary and next consumer

The optional [compiled Liang provider](HYPHENATION_LIANG.md) adapts audited English
and Danish plain UTF-8 resources into static tables. Other providers can adapt libhyphen dictionaries,
application data or another host language implementation. The generic API does not
parse TeX syntax. Such a provider owns pattern loading, exceptions, language aliases,
case/lccode behavior and left/right/compound minima. Numeric pattern weights are
match machinery, not Litryn break-quality scores.

Only individually audited en-us/da sources are retained for the optional provider.
Every additional data pack must audit each retained core
language source independently, pin its version/commit, record per-language licence
and provenance, minima, and pattern/exception hashes. An umbrella package licence
is not sufficient evidence for every retained file. Resource loading and any host
service access remain outside this offline generic target.

The [paragraph optimizer](PARAGRAPH_OPTIMIZATION.md) now consumes these candidates
alongside base opportunities. It preserves candidate indices/whole-word provenance
and authorizes selected automatic transforms through the private composition engine.
Discovery itself still owns no penalties, display shaping or line selection. Greedy
composition remains independent. The interactive optimizer now combines certified
safe range/prefix evaluation with exact transformed-edge fallback; the exact optimizer
remains its differential oracle. Dense automatic edges use certified preparation with exact
fallback.

Authored U+00AD is transparent to compiled Liang matching when it occupies one
non-HardBreak scalar EGC. Whole-word patterns and exceptions retain their context;
real EGC positions preserve logical ranges and map colliding candidates to the
boundary after SHY. Generic hyphenation owns duplicate suppression. Other unsupported
EGCs still terminate provider words. See [the matching contract](HYPHENATION_LIANG.md).

## Document policy integration

The optional document policy connects discovery to paragraph-wide optimized selection.
Its conservative Latin display callback inserts checked, actually shaped U+2010 at a
selected automatic boundary, without consuming or changing logical word bytes.
ORIGINAL portions retain independently proved editable endpoints; INSERTION owns no
source range or mutation target. Native logical word movement ignores the generated
mark. The English Example includes both story and unique-forward cross-break editing.
At an authored SHY the same callback replaces the SHY with U+2010, consuming it; it claims no
other spelling-changing display transform.

The owning source/profile contract and remaining acceptance are in
[EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md).
