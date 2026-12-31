# Unicode text conformance and editing proof

Production editing and optional typesetting share one pinned utf8proc snapshot for
Unicode grapheme segmentation while the dependency-free core remains independent.
Typesetting independently calls the same stateful API; its coherent Unicode-18
SheenBidi/optional HarfBuzz pins are documented in
[TYPESETTING.md](../../docs/TYPESETTING.md). This directory
contains the conformance corpus, audit tooling and allocation traps.

`../../dependencies/utf8proc/` is the imported utf8proc 2.12.0 snapshot recorded in
`manifest.json`. `data/GraphemeBreakTest.txt` is the pinned Unicode 18.0.0
GraphemeBreakTest corpus. Imports and notices are byte-preserved; no build/runtime
download is required.

## Conformance and audit

Litryn's current Unicode generation is **18.0.0** (UAX #29 revision 49, UAX #9
revision 52). All inputs come from the final versioned UCD, including the complete
bidi corpora. `manifest.json` records exact official URLs and SHA-256. The
[SheenBidi patch manifest](../../dependencies/sheenbidi/LITRYN_PATCHES.md) separates
upstream 3.0.0 bytes, manual script/tool patches and generated Unicode-18 tables.
Neither generation nor tests download files.

With typesetting enabled, `litryn_bidi_conformance` is a plain-C official-corpus
probe. It checks 490846 BidiTest vectors (770241 direction cases) and 91707
BidiCharacterTest vectors, plus Jurc/Pcun/Seal range and script controls. Its line
reordering checks are test-only; production keeps logical order. The
`litryn.bidi_wrong_level_control` test must fail an intentionally wrong expectation.

The core's word and sentence boundaries (default UAX29, no locale tailoring) are checked by
`litryn.unicode_word` against the pinned `data/WordBreakTest.txt` (1944 vectors) and
`data/SentenceBreakTest.txt` (512 vectors); `tools/generate_word_tables.py` builds their one
property table from the pinned `WordBreakProperty.txt` and `SentenceBreakProperty.txt`, with
which scalars are of one grapheme with a space beside them from `GraphemeBreakProperty.txt`, and
`--check` proves the checked-in table matches.

```sh
build-validation/gcc-release/litryn_bidi_conformance \
  tests/unicode/data/BidiTest.txt tests/unicode/data/BidiCharacterTest.txt
```

The grapheme corpus has 853 vectors, 3061 positions and 661 nonbreaks. GB9c witnesses
at final corpus lines 871/875/879 pin the Balinese/Bengali/Zanabazar changes: one EGC
where Unicode 17 produced two. Generic typesetting proves one fallback per new EGC and
refuses a genuine shape-style split inside it. No source normalization is added.


Run the repository audit first:

~~~sh
python3 tests/unicode/audit.py
~~~

Configure a Release build with the optional proof targets:

~~~sh
cmake -S . -B build-unicode-gcc -DCMAKE_BUILD_TYPE=Release \
  -DLITRYN_BUILD_UNICODE_PROBE=ON
cmake --build build-unicode-gcc -j
ctest --test-dir build-unicode-gcc -R 'litryn.(unicode_|editing)' \
  --output-on-failure
build-unicode-gcc/tests/unicode/litryn_grapheme_probe \
  tests/unicode/data/GraphemeBreakTest.txt
~~~

The grapheme probe requires the exact pinned version and all official vectors. Its
`--negative-control` deliberately reverses one expected boundary and must fail with
ordinary exit status 1 rather than crash.

Clang uses the strict target-local warning policy in
[DEVELOPMENT.md](../../docs/DEVELOPMENT.md), without source-specific demotions.
Sanitizer runs use a separate Clang Debug configuration with
`LITRYN_ENABLE_SANITIZERS=ON`, leak detection, and UBSan halting enabled.

## Wasm proof

With Emscripten active, the same conformance source can be built for wasm32.
The official corpus is embedded as test data; JavaScript does not decode, repair, or
reinterpret document bytes.

The normal browser host remains a separate production-style build with no corpus linked
into it. Browser acceptance exercises actual backward/forward deletion through it.
