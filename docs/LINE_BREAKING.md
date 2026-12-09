# Paragraph line-break opportunities

The optional private `litryn_linebreak` service analyzes legal Unicode 18 UAX #14
revision-57 opportunities from immutable `litryn_typesetting_result`. It applies a
more restrictive Litryn EGC rule and classifies whether current shaping can be cut
at each legal boundary. It does **not** select physical lines.

## Authority and build boundary

```text
linebreak -> typesetting -> itemization -> typography -> quantity -> authored/source
    |
    +-> libunibreak (line-breaking runtime only)
```

`LITRYN_BUILD_LINEBREAK` defaults OFF and requires `LITRYN_BUILD_TYPESETTING=ON`.
An inconsistent request fails configuration. `litryn::linebreak` is a private
static target; its backend is `litryn_libunibreak`. Core, editing and typesetting
have no upward dependency. Editing may be OFF when building the libraries with
TESTS/CLI OFF. HarfBuzz and fonts are unnecessary for generic tests. Normal native
validation enables generic line breaking; the HarfBuzz adapter remains independent.
No configure/build step downloads or generates dependency data.

The backend is [libunibreak at exact upstream commit
bc89397f374af46dfd4870fb19aa44ae0a609a93](../dependencies/libunibreak/README.md),
**plus a tracked Litryn Unicode-18 / UAX-14-revision-57 patch**, not an upstream
Unicode-18 release. Three tables are regenerated from final versioned Unicode
inputs; the LB12a BA/GL pair is patched. Only line-breaking and its shared lookup
primitives are retained, with zlib/libpng notices. utf8proc remains the EGC authority,
SheenBidi the bidi/script authority, and shaping clusters remain backend results.
All production Unicode layers target 18.0.0.

## Analysis and logical coordinates

`litryn_linebreak_analyze(allocator, typesetting, out_report)` visits the supplied
Paragraph/scalar vectors in logical order. It projects existing scalar values into
one reusable temporary UTF-32 buffer, and obtains dependency statuses in a second
buffer. It does not read source, decode UTF-8 again, walk authored nodes, rerun
itemization/typography, call fallback/shaping, or inspect glyph advances.

The dependency runs once per nonempty semantic Paragraph, using neutral `"-strict"`
mode. This implements default LB1 CJ → NS without a language override; NULL would
select upstream's CJ → ID tailoring. No typography language is chosen arbitrarily
for a whole Paragraph. Batch analysis retains upstream's necessary lookahead.

Every published boundary is a **result-global itemization UTF-8 byte offset**.
Only OPTIONAL and MANDATORY records are published, in logical Paragraph order.
Paragraph records retain input Paragraph index, logical range and opportunity range.
Each opportunity identifies its Paragraph, boundary, kind, shape-safety enum,
`hard_break`, `terminal`, and independent `uax_mandatory` flags, plus the actual
logical forced-separator range (zero length for an ordinary endpoint). Provenance/context/run boundaries alone never
create legal opportunities.

Canonical HardBreak stays logical U+000A and yields a mandatory boundary immediately
after that scalar. Leading and consecutive HardBreaks remain distinct; bidi's
analysis-only U+2028 substitution is not used here. Every Paragraph has a terminal
mandatory boundary, including empty Paragraphs. A trailing HardBreak and Paragraph
end at the same coordinate share one record with both flags true. No separator
bytes are invented. `uax_mandatory` preserves backend MUSTBREAK even at the
terminal; ordinary terminal promotion leaves it false. Separator ranges cover
HardBreak, LS, VT, FF, NEL, CR, LF and combined CRLF when admitted upstream.
Existing typesetting bidi-boundary refusals are unchanged. A result containing no Paragraphs contains no opportunities.

The dependency's terminal INDETERMINATE status is replaced by the explicit terminal
mandatory record (UAX LB3). A break inside a stored extended grapheme cluster is
suppressed as a **Litryn higher-level restriction**, not a change to UAX tables.
For example default UAX14 permits after SP in `a SPACE COMBINING_ACUTE b`, while
utf8proc keeps SP + Extend in one EGC. The restriction counter makes this visible.

## Unicode legality versus shape safety

A legal ordinary opportunity is `REQUIRES_RESHAPE` when it lies strictly inside a
logical shaping cluster, or at a cluster start whose aggregated flags contain
`LITRYN_TYPESETTING_UNSAFE_TO_BREAK`. Otherwise a cluster boundary is `SHAPE_SAFE`.
Paragraph ends and canonical HardBreak boundaries are true shaping-context edges
and are always safe. Lookup uses the logical cluster table across shape-run
boundaries; RTL glyph array order is irrelevant. Zero-glyph runs still have the
full-range logical cluster supplied by typesetting, so an interior break in such
a run also requires reshape.

A legal-but-unsafe opportunity is **retained**, never silently deleted. The tests
use `a SPACE b` at byte boundary 2: individual unflagged scalar clusters make it
safe; a combined cluster, an unsafe-start flag, or a zero-glyph full-range cluster
make the same legal opportunity require reshape. A changed style/run boundary
can also carry an unsafe-start flag. No backend token is retained or re-obtained,
and no reshaping happens during analysis.

Future source inspection follows:

```text
opportunity logical boundary
  -> typesetting cluster / logical range
  -> itemization mapping pieces
  -> actual authored/source provenance
```

Break records contain no guessed source coordinates. Many-to-one whitespace
mapping is preserved; no second text or source-mapping representation is created.

## Ownership, failures and work

The result owns Paragraph/opportunity vectors and borrows immutable typesetting:

```text
linebreak lifetime <= typesetting <= itemization <= typography <= authored
```

Source and CST may already be destroyed. `litryn_linebreak_get` exposes immutable
borrowed arrays; `litryn_linebreak_destroy` releases all result storage. Caller
allocator context lives until destruction. Temporary scalar/status buffers are
released before return. The backend performs no allocation or global setup.
Operational errors leave the complete output report untouched; no partial result
is published. A retry uses the same immutable input. There is no new semantic
refusal domain for validated typesetting input.

Work counters record Paragraphs, scalars, dependency boundaries examined, optional
and mandatory opportunities, EGC restrictions, safe/reshape-required opportunities,
logical clusters advanced and peak temporary scalar count. Work is proportional to
selected typesetting material and output, with one monotone cluster cursor. The
0/100/1000 unrelated-Paragraph witness resolves the same selected Paragraph and
requires equal work/allocation counts; no whole-document scan occurs here.

## Validation

```sh
python3 tools/validate.py linebreak
python3 tools/validate.py modules
python3 tools/validate.py headers --private --compiler gcc
python3 tools/validate.py headers --private --compiler clang
python3 tools/validate.py native
```

The independent C dependency probe checks all **19,346 final LineBreakTest vectors,
80,131 positions, 32,021 allowed positions**, before EGC/shape restrictions. It has
no skips, a mutated-expectation negative control, and named revision-57 FIGURE DASH,
EN DASH, SOFT HYPHEN and BA/GL controls. Corpus/input/runtime hashes are checked by
`tests/unicode/audit.py`. [Dependency maintenance](../dependencies/libunibreak/LITRYN_PATCHES.md)
is offline and opt-in. Generic semantic/fake-shaper tests cover shape safety,
forced/empty boundaries, mapping, fragmented/reusable input, source/CST detachment,
allocation failure/retry and locality. The same probes build for Wasm/Node.

## Next consumer and non-goals

The next consumer, [horizontal lineflow](LINE_FLOW.md), now implements deterministic
measurement, physical line selection over reusable shaping and per-line bidi
construction. It retains explicit unsafe/soft-hyphen reconstruction handoffs.
The separate [reconstruction service](LINE_RECONSTRUCTION.md) now handles unsafe
shaping with unchanged logical text. Concat-safety flags do not affect UAX legality
or this layer's UNSAFE_TO_BREAK classification. The sibling [discretionary service](LINE_DISCRETIONARY.md) transforms selected SHY
display material under caller policy. [Complete composition](LINE_COMPOSITION.md) consumes these unchanged opportunities and publishes final display lines. [Justification](JUSTIFICATION.md) now derives spacing adjustments without changing those lines.

This layer has no width constraints, fixed-point geometry, greedy/Knuth-Plass
fitting, actual break selection, reshaping, final bidi L1/L2, visual line records,
justification, dictionary hyphenation, tracking, protrusion, pagination, rendering
or caret geometry. U+00AD opportunities follow default Unicode; visible hyphen
transformation when selecting one belongs to discretionary caller policy.
`UNSAFE_TO_CONCAT` is used by the two patch services, not opportunity classification.
Language-specific UAX tailoring remains deferred.

[Automatic hyphenation](HYPHENATION.md) is a separate optional consumer. It borrows
these opportunities and stored EGCs, builds value-equal resolved-language spans, and
suppresses automatic candidates at existing UAX/SHY boundaries. It never appends to
these arrays or changes their legality/shape safety. It
[paragraph optimization](PARAGRAPH_OPTIMIZATION.md) combines the two immutable candidate sources.
