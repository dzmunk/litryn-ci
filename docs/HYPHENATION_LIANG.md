# Compiled Liang hyphenation

`litryn::hyphenation_liang` is an optional private C17 provider for the existing
`litryn_hyphenation_provider_fn` boundary. `LITRYN_BUILD_HYPHENATION_LIANG` defaults
OFF and requires HYPHENATION ON. The generic service remains independently usable
with any host provider. Nothing enables these packs implicitly in editing, greedy
composition or paragraph optimization. No optimizer scoring rule changes.

## Resources and matching policy

[Audited resources](../dependencies/hyphenation/README.md) retain only five exact
files from `CTAN-2026.02.21`, commit `bf00fcd3fda64ff2d4325744083b6c97b9f02755`.
The per-language core metadata is the licence/minima authority. US English uses
Kuiken's notice-preserving permission, version 2005-05-30 and minima 2/3. Danish uses
the offered MIT licence, version 2011-01-11 and minima 2/2. English has 14 exception
words; Danish has none. Upstream text is audit/generation input, not runtime data.

The immutable registry accepts exactly `en-us` and `da`. `en`, `en-gb`, `da-dk` and
unknown tags are unavailable, with zero emissions; there is no tag truncation.
Language comes from the normalized typography value in the generic request.

An EGC is a word character only if it has exactly one stored scalar in the pack's
explicit map. English maps a–z and A–Z. Danish additionally maps å/æ/ø and Å/Æ/Ø.
Mapping is one scalar/EGC to one symbol. Punctuation, whitespace, unsupported
combining clusters, emoji and controls other than the SHY rule below end a word.
There is no locale lookup, Unicode database, normalization, length-changing fold
or independent segmentation.
Same-language font/style/provenance boundaries remain transparent because the
provider consumes the generic maximal language span and stored EGCs.

A stored EGC containing exactly one U+00AD scalar and not marked HardBreak is
transparent authored metadata. It neither adds a matching symbol nor ends a word.
Patterns and exceptions see the same orthographic symbol sequence with or without
SHY. This is the only transparent unsupported character; other unsupported EGCs
still terminate words. SHY is not added to any pack alphabet or generated trie.

Matching symbols retain their actual EGC byte start/end. A break maps to the next
real symbol's logical start, after any intervening SHYs. Emitted whole-word ranges
span the first through last real symbol, including internal SHY bytes; leading or
trailing SHYs do not extend the range. No stripped UTF-8 buffer is needed. Logical
text and provenance remain unchanged. The generic hyphenation service suppresses
candidates colliding with authored-SHY/base opportunities; the provider neither
looks up base breaks nor removes other candidates from the word.

## Compiler and immutable representation

`tools/compile_hyphenation.py` strictly decodes UTF-8 plain pattern/exception rows.
Accepted input has one nonempty token per LF-terminated row, a final LF and no NUL,
whitespace or TeX syntax. Pattern symbols belong to the audited alphabet, with `.`
only at an edge and single ASCII 0–9 weights. Empty effective patterns, adjacent
digits, unsupported scalars and conflicting duplicate patterns fail. Equivalent
duplicates deduplicate deterministically. Exceptions are nonempty folded words
with strictly interior unique hyphen positions; conflicting duplicates fail.

Patterns become numeric lexicographically ordered flat trie nodes/edges with
terminal byte weight programs. Sorted exception words and break arrays support
binary lookup. Scalar/case tables and descriptors are typed static const C arrays;
there is no native-struct serialization, byte order dependency, loader, magic
header or mutable initialization. The opaque registry exposes no caller-supplied
pack view. Generator validation proves all ranges, child IDs, tree topology,
sorted unique edges, mappings, exception ranges and weight lengths/values; negative
controls corrupt each of these invariants. Generated storage is excluded from
manual formatting and source tidy rules.

All stored indexes/counts are checked u32. Maximum pattern depth is bounded by
UINT32_MAX-3; weight lengths equal matched depth+1. Array counts, offsets and
exception lengths must fit u32; no value truncates. Actual English/Danish depths
are 9/8, nodes 8399/1676, edges 8398/1675 and alphabets 26/29. No timestamps,
absolute paths, locale sorting or randomized IDs appear in generated output.
`--check` regenerates in memory and checks committed bytes and manifest counts.
The compiler is opt-in development tooling; normal runtime builds need no Python.

An independent reference matcher scans parsed source patterns directly and does
not traverse the generated trie. Committed fixtures contain 32 real words/case
variants plus 128 deterministic pattern-derived words. The compiler verifies their
expected byte positions and emits a C fixture table. C tests compare the production
provider against all 160 expectations. Real examples include English `hyphenation`
(offsets 2,6), exception `associate` (2,4), exception `project` (none), Danish
`københavn` (UTF-8 offsets 3,6), `æbler` (3), `blåbær` (4) and uppercase variants.

## Runtime and ownership

Initialize a caller-owned `litryn_hyphenation_liang_context` with an explicit
allocator, `litryn_hyphenation_liang_builtin()` registry and zeroed work counters.
Use `litryn_hyphenation_liang_provide` directly as the generic callback. The registry
and packs have static immutable lifetime; no destruction, global cache or lazy
initialization exists. Do not share a mutable context concurrently without host
coordination; independent contexts share the immutable tables safely.

For each word, scratch records map folded symbols to stored EGC byte start/end.
Matching uses conceptual boundary sentinels, never inserted text. Each start walks
sorted trie edges, overlaying terminal weights by maximum. Odd final positions
survive the pack minima. An exact folded exception overrides all pattern scores;
its positions are still restricted by minima. Candidates emit synchronously in
logical order with the real whole-word range and global UTF-8 boundary. Numeric
pattern weights never become optimizer penalties or visible-hyphen policy.

Two reusable operation-local vectors hold word records and scores. Storage is
O(maximum word length in the request), with geometric growth and no per-pattern
allocation. Runtime words are limited to UINT32_MAX-3 symbols and checked size_t /
allocator limits. Trie traversal is O(W*D*log A); A is at most 29 for these packs and D at most 9.
Each terminal overlay costs at most D+1, giving a conservative full matching bound
of O(W*D*(log A+D)) plus exception lookup. These are small fixed pack bounds,
independent of total pattern count. No scan of
all patterns, source owners or unrelated Paragraphs occurs.

Every exit frees scratch. Callback operational errors propagate through generic
hyphenation, which preserves its complete caller report on failure. Provider work
and availability commit only after a successful callback; if a later span fails,
earlier successful span counters remain caller diagnostic data. Reset the context
before retry when comparing whole-operation counters. No request, emitter, source,
CST, token, word array or candidate array is retained.

## Integration and validation

A real English provider fixture supplies `hyphenation` candidates at 2 and 6. The
exact optimizer selects 6 at measure 70 with fake design metrics; a separate test
policy inserts U+2010, producing `hyphen‐ation`, line advances 70/50 and explicit
zero-length INSERTION provenance. Underlying logical bytes remain `hyphenation`.
The provider itself has no display policy, font/shaper callback or layout dependency.

Run `python3 tools/validate.py hyphenation_liang` for hash audit, deterministic
regeneration, compiler negative controls, real packs and generic/optimizer tests.
`hyphenation` remains the dictionary-independent generic profile. Native, sanitizer,
private headers, module gates, source static analysis and Wasm/Node are required.
The tests cover detached source/CST, 0/100/1000 unrelated Paragraphs, an 8192-symbol
word with and without 255 periodic SHYs, all scratch-allocation failures, emitter
failure and immutable lower arrays. Matching-symbol count, trie transitions,
overlays and allocation attempts agree between the two long inputs; only visited
EGCs and logical ranges change. Independent source-pattern reference fixtures also
map SHY-bearing logical strings back to exact original UTF-8 coordinates.

For `hy<SHY>phenation`, provider boundaries 4/8 share word range [0,13); generic
analysis suppresses byte 4 and retains byte 8. Noncolliding SHY leaves both pattern
positions available. `as<SHY>sociate` retains exception lookup and its other break;
`as<SHY>so<SHY>ciate` suppresses both exception duplicates in one word. Danish
`kø<SHY>benhavn` maps breaks to bytes 5/8 over [0,12). Optimizer fixtures vary only
measure (120/170 with deterministic fake metrics), selecting the authored boundary
or surviving automatic boundary through unchanged scoring and display policies.

The exact paragraph optimizer remains the reference oracle. The explicit interactive
entry scores certified safe edges with range/prefix facts and retains exact transformed
evaluation. Real packs increase candidate density and must not be enabled implicitly.
Certified preparation is described in [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md). This
provider adds no pattern loading.

## Document policy integration

The editor's source-backed default-language control admits exact normalized `en-us`
and `da` plus truthful other tags. No alias is guessed: `en`, `en-gb` and `da-dk` remain
unavailable packs, not invalid languages or English substitutions. Pack discovery,
selected automatic breaks and unavailable spans have separate native counters. The
English and Danish Examples run through the same compiled provider and coordinator
as native static/saved-file rendering; no runtime resource download is introduced.

The owning source/profile contract and remaining acceptance are in
[EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md).
