# Litryn Unicode 18.0.0 patch

Upstream identity: SheenBidi 3.0.0, `cfe430e7375a7845b679adae9d51dac6deaa8858`.
Litryn patch identity: `unicode-18.0.0`. UAX #9 revision 52; UAX #24 Unicode 18.
The upstream release/version macros are unchanged. No algorithm or allocator fork
is introduced. The production unity runtime remains C.

## File classification

[manifest.json](manifest.json) exhaustively classifies retained files and stores
their current and original upstream hashes:

- **UPSTREAM UNMODIFIED**: all retained files except the files below.
- **LITRYN PATCH**: `Headers/SheenBidi/SBScript.h` appends the 8-bit identities
  JURC/PCUN/SEAL after Unicode-17 identities; `Source/API/SBBase.c` converts them
  explicitly to ISO tags Jurc/Pcun/Seal. No prerelease Chisoi identity is added.
- **LITRYN PATCH**: `Tools/Generator/PairingLookupGenerator.cpp` explicitly includes
  `<algorithm>` for `std::find`, and emits `<UBA/BracketType.h>` rather than a bare
  header name not found by the production include paths. These are generator
  portability fixes, not changes to UCD parsing or table calculation.
- **GENERATED FROM UNICODE 18 DATA**: the eight `.c`/`.h` files under `Source/Data/`
  (`BidiTypeLookup`, `GeneralCategoryLookup`, `PairingLookup`, `ScriptLookup`).
  Keep generator output formatting; never hand-edit lookup entries.

## Inputs and reproduction

The manifest lists official final `/Public/18.0.0/ucd/` URLs and SHA-256 for every
input used by generation: DerivedBidiClass, DerivedGeneralCategory, BidiBrackets,
BidiMirroring, Scripts, PropertyValueAliases, PropList and DerivedCoreProperties. Files are stored once in
`tests/unicode/data/`; their complete shared manifest additionally pins grapheme
inputs and both bidi conformance corpora. No draft/alpha/beta data is used.

From the repository root, with an explicitly installed C++14 compiler:

```sh
python3 dependencies/sheenbidi/regenerate.py          # reproduce and compare
python3 dependencies/sheenbidi/regenerate.py --write  # intentional regeneration
python3 tests/unicode/audit.py
```

This script verifies input hashes, builds only the retained upstream generator in
a temporary directory, runs it offline, then compares/writes its eight outputs.
It is never invoked by CMake or ordinary validation. Normal checked-out builds
need only a C17 compiler; the official conformance probe is C, not upstream C++.

The C probe tests all final BidiTest/BidiCharacterTest vectors, exact levels,
base direction and expected line ordering. Its line API use is test-only and does
not introduce final visual ordering in Litryn production typesetting. It also
checks new-script starts/interiors/endpoints and adjacent unassigned/other-script
boundaries. Generic typesetting tests exercise new scalars through actual script
analysis, EGC fallback and shaping callbacks, including fragmented/reusable input.
