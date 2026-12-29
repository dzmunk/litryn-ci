# Typesetting providers and conformance

This document pins the third-party providers of [text composition](TEXT_COMPOSITION.md): their
versions, build isolation, data and conformance evidence. What each stage does with them is
TEXT_COMPOSITION's.

## Targets and Unicode compatibility

~~~text
litryn_typesetting_harfbuzz -> litryn_typesetting -> litryn_core
                |                    |      |
        optional HarfBuzz       SheenBidi  utf8proc <- litryn_editing
~~~

`LITRYN_BUILD_TYPESETTING` and `LITRYN_BUILD_HARFBUZZ_ADAPTER` both default OFF.
The adapter requires typesetting explicitly; an inconsistent configuration fails.
Core has no third-party dependency. Typesetting can build with editing OFF and
never calls editing. Its tests exist only when its target does.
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
| UAX #14 | libunibreak + Litryn Unicode-18 / revision-57 patch | `bc89397f374af46dfd4870fb19aa44ae0a609a93` |
| Optional shaping adapter | HarfBuzz 14.5.0 | `863d3f7787c6df18d20e4535c5906bf3eb803bd5` |

SheenBidi's retained C unity runtime and notices are under
[dependencies/sheenbidi](../dependencies/sheenbidi/README.md). `modules` checks its
file hashes and the final UCD input hashes. Upstream SheenBidi remains version
3.0.0 (originally Unicode 17); Litryn regenerates its bidi/category/bracket/mirror/
script tables from final Unicode 18 data and appends Jurc, Pcun and Seal script
identities/tag conversion. See its [patch manifest](../dependencies/sheenbidi/LITRYN_PATCHES.md).
UAX #29 revision 49 and UAX #9 revision 52 conformance use final Unicode 18 corpora; an isolated
probe tests SheenBidi's official L1/L2 expectations.
[libunibreak](../dependencies/libunibreak/README.md) is not an upstream Unicode 18 release: three
tables are regenerated from final Unicode 18 inputs, the LB12a BA/GL pair is patched, and a break
that waits for the character after it is taken back where it was made
([patches](../dependencies/libunibreak/LITRYN_PATCHES.md)); only line breaking and its lookup
primitives are retained, with their zlib/libpng notices. Its independent C probe checks all
**19,346 final LineBreakTest vectors, 80,131 positions, 32,021 allowed**, before Litryn's grapheme
and shape restrictions, with no skips, a mutated-expectation control and named revision-57 FIGURE
DASH, EN DASH, SOFT HYPHEN, BA/GL and lookahead controls; `tests/unicode/audit.py` checks corpus,
input and runtime hashes. Dependency maintenance is offline and opt-in.
HarfBuzz is optional and exactly pinned. Adapter ON defaults to
`LITRYN_HARFBUZZ_PROVIDER=vendored`, building the unmodified upstream snapshot in
[dependencies/harfbuzz](../dependencies/harfbuzz/LITRYN_PROVENANCE.md) offline.
The optional `system` provider requires exactly `harfbuzz=14.5.0` and `harfbuzz-subset=14.5.0`
through pkg-config.
Unknown providers fail configuration. Compile-time and runtime version guards
remain authoritative for both providers; no other release is substituted.
A Unicode upgrade must coordinate all these dependencies, notices/manifests,
conformance data, typesetting fixtures and editing Unicode fixtures.

## HarfBuzz build isolation

The full unmodified 14.5.0 commit snapshot and per-file hashes are committed under
`dependencies/harfbuzz`. Litryn-owned `cmake/harfbuzz/CMakeLists.txt` invokes the
upstream multi-source CMake library build in a separate directory scope. A private
`litryn_harfbuzz_dependency` interface connects either provider to the adapter, and
`litryn_harfbuzz_subset_dependency` the subsetter to the PDF writer (`text_svg`) alone;
generic typesetting and every downstream layout target remain backend-neutral.
No fetch, generated amalgamation, global compiler flags or upstream installation
is involved. Litryn stays C17; only vendored-adapter configurations enable C++.

The shaping library retains font/face/buffer/shape APIs, glyph flags, monotone
clusters and BOT/EOT. The subset library writes the PDF's embedded fonts
([OUTPUT](OUTPUT.md#pdf-fonts)): its plan, glyph set, table drop list, flags and variation pinning,
nothing else. Utilities, raster/vector/GPU libraries and demos,
Cairo, FreeType, Graphite2, GLib/GObject, ICU, CoreText, Uniscribe/GDI/DirectWrite
and introspection are disabled. Upstream's CMake frontend defines no tests,
documentation or benchmark targets. Python/pkg-config discovery is disabled in
this scope. A parent `freetype` target is rejected because this upstream frontend
would otherwise enable FreeType implicitly. Upstream headers are system includes
for Litryn warning checks; upstream source is not formatted or tidied by Litryn.

An upgrade is an explicit pin/provenance/Unicode compatibility change, never an
automatic latest-version update. Revalidate generic publication, cluster
monotonicity, BOT/EOT, UNSAFE_TO_BREAK, UNSAFE_TO_CONCAT and its capability,
a run's context, reconstruction, discretionary transformation, composition, optimizer evaluation
and replay, and native/Wasm determinism. Keep the exact compile/runtime guards.

### A run's context

Each run is shaped in a buffer of its own text, the paragraph around it given as the buffer's
context (`litryn_typesetting_shape_request`). HarfBuzz 14.5.0 reads that context only for the
joining type of the characters beside the run (Arabic and the other joining scripts) and to decide
whether a mark that begins the run needs a dotted circle; no GSUB or GPOS lookup, in any face,
matches a glyph outside the buffer. So a run's glyphs depend on its neighbours' text only through
those joining types, including whether the context is empty. On each side the adapter
can see the joining types through the first nontransparent character. Compare in order,
including each transparent character, since the buffer holds bounded context. When the
types differ, exclude text through the nearest nontransparent character on that side
from complete-run reuse. The adapter test uses Amiri to check that the beh after a
fatha changes form when the preceding letter changes its joining type. The pinned
table and Unicode category defaults produce the same classes in provider-free builds
(`tools/generate_joining.py`). A provider must observe this context contract. Replaying a
complete run needs no certificate for a cut inside it.

Every ASCII digit is non-joining. Adding or removing digits within a nonempty number
therefore leaves a non-joining character on both edges
([TEXT_COMPOSITION](TEXT_COMPOSITION.md#generated-numbers)). The adapter test shapes the
[digit context fixture](../tests/fonts/digit-context/README.md), whose `calt` substitutes x after a
digit and y before one: in one buffer they fire, and with the digit outside the run, as context,
they do not, whichever digit it is.

### Reusing part of a run

A provider must explicitly return `CONCAT_SAFETY_VALID` for both shapes. For a change
contained within one matching run, start before the change at a cluster boundary that is
also a grapheme boundary in both texts. Choose the far boundary after the change the
same way. Shape through the cluster at the far boundary, rounding out to a grapheme,
since the end of a buffer carries no flags. At each internal join every glyph of the
boundary cluster must be clear of both hazards in both shapes. A local kerning pair
can be safe to concatenate yet have a break flag that depends on the preceding glyph.
That flag is part of the retained record. The original run edges need no internal join.

The probe uses the paragraph's actual context. If a certificate is missing or the units
differ, shape the complete run. Preserve visual glyph order in both directions. Rebase
cluster offsets on the current text. Verification compares against a fresh shape even
when no entire paragraph was kept.

Within a certified first left-to-right run beginning at the paragraph start, the
matching text scan also checks relative logical, item and grapheme positions, scalar
lengths, levels and scripts. Equal scalar membership between complete grapheme
boundaries gives the same grapheme ranges. The matching run supplies their face.
The earlier records of all four kinds up to a common safe boundary can then stay
in their original chunks. Keep at least 512 clusters together and cut on a multiple
of 64 so a short run stays together and successive letters can fill one storage
block. A storage cut lies within the certified region. Only the remaining glyphs
are replayed or built. A letter can still require a complete paragraph analysis.

The fresh piece owns the paragraph and run metadata. A piece carrying a shared
beginning precedes it and holds only records. A cluster and its glyphs always stay
together. A line crossing a storage cut still measures a single run, and the same
piece readers supply the clusters and glyphs of a reconstructed line. Full-run
replay and other certified joins can still copy glyphs into new storage.

## Line-breaking word lists

The word lists of [dictionary line breaking](TEXT_COMPOSITION.md#dictionary-line-breaking) are
ICU's at tag `release-78.3` (commit `21d1eb0f306e1141c10931e914dfc038c06121da`),
`icu4c/source/data/brkitr/dictionaries/`, vendored
unmodified under `dependencies/line-dictionaries/` with ICU's `LICENSE` at that commit and a
manifest (`manifest.json`) pinning each file's SHA-256:

| File | Script | Words | Longest | Bytes | SHA-256 |
| --- | --- | ---: | ---: | ---: | --- |
| `thaidict.txt` | Thai | 26,383 | 20 | 493,054 | `3166abde40c0f44ab91c28f5ce96d7d1472cb7882e1c0bda0a72f8f69dba4274` |
| `laodict.txt` | Lao | 30,550 | 32 | 673,894 | `3c876934a3fa81031d2333525eafaca6a7c9f842e3b98f18c38880420afb5d36` |
| `khmerdict.txt` | Khmer | 81,028 | 19 | 2,031,114 | `87bee2d17cd5148aa36957eb05409eefc124de8ad519b81b789298ef3e60b5d9` |
| `burmesedict.txt` | Myanmar | 41,120 | 33 | 1,164,408 | `61d8abc3d9102b2f9bf0c9f44db0d7ab89b18172d8cd26832e4c83174bd8673b` |

(Longest is in scalars; every word is already NFC; Khmer and Burmese words may hold U+200C ZERO
WIDTH NON-JOINER and U+200D ZERO WIDTH JOINER.) All four are under the Unicode License v3
(`Unicode-3.0`), the notice each file's header names; the Lao list is also under Brian Eugene
Wilson and Robert Martin Campbell's two-clause BSD licence and the Burmese list under LeRoy
Benjamin Sharon's three-clause BSD licence, both reproduced in ICU's `LICENSE` and in the files'
headers, which stay with the bytes. All permit redistribution with the notice; the release ships
`LICENSE` beside the packs (the browser app's `LICENSES.txt`). The compiled packs are `thai`
144,175 bytes, `laoo` 196,245, `khmr` 568,723 and `mymr` 341,710.

## Validation

Normal `python3 tools/validate.py native` enables generic typesetting with HarfBuzz OFF;
`python3 tools/validate.py typesetting` is the focused loop. Unicode 18 grapheme, bidi and line-break
conformance are separate pinned-dependency proofs ([Unicode witnesses](../tests/unicode/README.md)).
The optional `litryn.typesetting_harfbuzz` smoke uses an empty face, not a system font;
`python3 tools/validate.py harfbuzz` builds the vendored provider and runs its version, trace,
reconstruction, discretionary, composition and optimizer tests. See [VALIDATION](VALIDATION.md) for
configuration gates.
