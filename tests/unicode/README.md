# Unicode text conformance and editing proof

Production editing and optional typesetting share one pinned utf8proc snapshot for
Unicode grapheme segmentation while the dependency-free core remains independent.
Typesetting independently calls the same stateful API; its coherent Unicode-18
SheenBidi/optional HarfBuzz pins are documented in
[TYPESETTING.md](../../docs/TYPESETTING.md). This directory
contains the conformance corpus, audit tooling, mapping/action witnesses, allocation
traps, and the optional full-pair regression reference.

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
property table from the pinned `WordBreakProperty.txt` and `SentenceBreakProperty.txt`, and
`--check` proves the checked-in table matches.

```sh
build-validation/gcc-release/litryn_bidi_conformance \
  tests/unicode/data/BidiTest.txt tests/unicode/data/BidiCharacterTest.txt
```

The grapheme corpus has 853 vectors, 3061 positions and 661 nonbreaks. GB9c witnesses
at final corpus lines 871/875/879 pin the Balinese/Bengali/Zanabazar changes: one EGC
where Unicode 17 produced two. Mapping fixtures retain exact original source and
survivor expectations; streaming action tests cover both deletion directions and
all source-piece splits. Generic typesetting proves one fallback per new EGC and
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

With Emscripten active, the same conformance/action sources can be built for wasm32.
The official corpus is embedded as test data; JavaScript does not decode, repair, or
reinterpret document bytes.

The normal browser host remains a separate production-style build with no reference
implementation or corpus linked into it. Browser acceptance exercises actual
backward/forward deletion through the current host.

## Production boundary-work regression

The test-only full-pair reference reverses two narrowly checked work shortcuts in
`src/editor_delete.c`: the consecutive-pair call gate and the pre-proved BOF/EOF
survivor seam. It evaluates every applicable consecutive scalar pair, retaining
strict decoding, atoms, projection/source mapping, outcomes and operation semantics.
It is a differential boundary-work reference derived from production, **not an
independently authored Unicode algorithm**. The pinned official conformance tests
remain required.

Production may stop deletion/range pair calls after its answer or survivor seam is
proved; navigation and formatting validation need every pair. Both implementations must decode the
entire relied-on input, including invalid suffixes. Comparisons require equal defined
selection extents, outcomes and retained-prefix results, equal traversal/decoding,
and non-increasing production pair calls. Navigation and formatting-validation counts are equal. Measurement
structures are not compared byte-for-byte.

Use a built native Unix Makefiles configuration with a GNU-compatible linker,
exported compile commands and object inspection (`CMAKE_NM`). The generator reuses
that build's compiler warnings, sanitizer flags, object files and link settings.
It diagnoses missing metadata and changed semantic transformation sites. No tools
or Unicode data are downloaded.

~~~sh
cmake -S . -B build-unicode-gcc -G "Unix Makefiles" \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DLITRYN_BUILD_BENCHMARKS=ON -DLITRYN_BUILD_UNICODE_PROBE=ON
cmake --build build-unicode-gcc -j
python3 tests/unicode/work_sharing.py build-unicode-gcc /tmp/litryn-unicode \
  --controls --backend-trap
/tmp/litryn-unicode/work-sharing
~~~

In a build configured with `-DLITRYN_PROFILE=editor`, which has the editor host and its
session corpus, the generator also links `session-reference` (in another build it says so and
skips it):

~~~sh
/tmp/litryn-unicode/session-reference
~~~

Run executables from the repository root (the corpus path is relative). Generation
alone does not execute those comparison/integration suites. `--smoke` on the generator
also runs the small direct/projected/range/navigation comparisons. With editing/tests
enabled, the optional native Unicode CTest path includes
`litryn.unicode_reference_smoke` on the supported generator/linker platform. It builds,
checks object symbols, links and runs the smoke using the backend trap; the heavy
corpus, controls, host histories and timing matrices remain opt-in. Other generators
and platforms retain the independent conformance/mapping targets.

The three renamed objects (`observed`, `reference`, `full_pair`) each isolate all ten
stream exports, including `validate_range`, `boundary_query` and
`boundary_validate_range`, `validate_text_seam`, `validate_document_seam` and
`boundary_validate_replacement`. Replacement checks its two actual payload seams
without requiring a valid direct deletion seam.
Document survivor validation omits the selected interval and carries grapheme state
from the first retained prefix into the last retained suffix. Join validation streams both
Paragraphs without restarting segmentation, deferring only the first synthetic EOF
boundary. Formatting validation consumes all consecutive pairs
and checks both endpoints without a deletion survivor pass. Actual object
exports are checked; compiler-generated ASan bookkeeping has narrow exceptions.
`integrated.o` supplies the normal names only in the scratch reference executables.
Link maps prove that their link never extracts the production stream TU from the
normal archive. Normal archives, CLI and Wasm targets remain production-only.
Generated sources, objects, executable link maps and control logs stay in OUTPUT.

`--backend-trap` substitutes the optional trapped utf8proc archive in **all** generated
executables. Every segmentation call also runs under the harness's `litryn_allocate`
trap. Fixture/Paragraph projection acquisition allocates before that interval; the
owned projection stays alive until all stream queries finish. The backend trap
rejects allocation/deallocation inside utf8proc itself.

The harness builds each fixture on the authored frontend alone (lex, parse, lower) and
takes the first Paragraph's formatted text as the session's planners acquire it; it compiles
and links like `litryn_unicode_work_sharing`, a probe-build target on `litryn::editing` that is
never built itself.
The cold array oracle retains direct sole-Text fixtures and official raw scalar
boundary assertions. Ordinary whitespace folds and HardBreak formatting coverage
are applied explicitly for source-adapter comparisons: 853 official vectors retain
2,756 original boundary positions, while normalized adapter queries comprise 5,508
direction cases. Explicit atoms keep complete source extents. Generic `\paragraph`
fixtures have no formatted text; eligible explicit bodies use `\document`.
Hand-specified projected scalar/source representatives cover Strong/Emphasis
nesting, cross-wrapper combining marks and regional indicators, space/break atoms,
checked ranges, both navigation directions, dual-representative exact resolution and
complete outward correction validation. Cross-leaf navigation grants no deletion
permission. `session-reference` is the session's text-edit corpus
(`litryn.session_text_edits`) linked with the reference stream in place of the production
one, built where the editor host is: every row's exact bytes, equality to a cold session and
one Undo step hold on either stream.

Named semantic controls must compile, run and exit normally with status 1 at their
specified independent assertion. A transform/link failure, crash or sanitizer report
fails the control:

| Control | Intended mutation and witness |
| --- | --- |
| `suffix` | Stop decoding after deletion discovery; invalid suffix must refuse |
| `seam` | Reset survivor state at the removed extent; RI survivor must remain selected |
| `fragment` | Reset only direct Text fragment state; escaped combining atom must stay complete |
| `atom` | Shorten the selected source extent; complete escaped atom must survive the assertion |
| `projected-fragment` | Reset only projected fragment state; right navigation must cross the whole combining cluster |
| `navigation-suffix` | Stop decoding after finding a navigation answer; invalid projected suffix must refuse |

In a configured sanitizer build run the same commands with
`ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1`. Controls release fixtures
before their intended assertion so sanitizer failures cannot masquerade as success.

Optional larger work/timing matrices:

~~~sh
/tmp/litryn-unicode/work-sharing --bench > /tmp/litryn-unicode/kernel.jsonl
python3 tests/unicode/summarize_work_sharing.py /tmp/litryn-unicode/kernel.jsonl
~~~

Run heavy timing sequentially without sanitizers. No latency claim follows from
these correctness checks. Current performance expectations are in
the editor performance record.
